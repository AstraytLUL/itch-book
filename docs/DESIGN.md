# ITCH Order Book Replay Engine: Design Doc

Dec 9, 2026 · @Astrayt

## Summary and goals

The project is a C++20 engine that replays a full day of NASDAQ TotalView-ITCH 5.0 market data, rebuilds the limit order book for every symbol, and reports throughput and per-message latency.

Target CV line: "C++20 ITCH 5.0 feed handler and order book: replays a full trading day at N M msgs/sec, p99 book update X ns, lock-free SPSC handoff, zero heap allocation on the hot path." N and X are measured at the end, not chosen in advance.

Outcome (Dec 12, 2026): built and measured on the full day `01302019.NASDAQ_ITCH50` (368M messages):
- **Throughput:** 16.9M msgs/s threaded and 14.4M inline, against 5.0M for the baseline.
- **Latency:** p99 book update of 331 ns, against 961 ns for the baseline.
- **Correctness:** the differential test matches the baseline on every event.

Where the result differs from this plan, the text below has been corrected. The main differences:
- **Threaded is faster than inline,** the opposite of the prediction.
- **Memory:** price-level vectors may grow on the hot path, and the growth is counted.
- **Not built:** the pooled baseline, the queue comparison benchmark and fuzzing.

Numbers and reasoning are in `PERF_LOG.md`.

Goals:

- Correct book reconstruction for all symbols, verified against an independent reference implementation
- A naive baseline and an optimized version in the same repo, so every speedup claim has a before and after
- Every hot-path component small enough to explain line by line in an interview
- Total size of roughly 1,500 to 2,500 lines excluding tests (estimate)

Non-goals:

- Networking. Input is a file, not a live MoldUDP64 or SoupBinTCP session
- A matching engine in v1. ITCH is post-match data, so replaying it never exercises matching logic (see Open decisions)
- Strategies, order entry, or risk checks
- Portability beyond Linux x86-64

## Where this sits in a real trading system

The project is a miniature of the feed handler and book builder, the first stage of every electronic trading system, and it has no business value as standalone software.

| Real use | What the production component does | What this project reproduces |
| --- | --- | --- |
| Live trading | Decodes exchange feeds into an in-memory book that every strategy reads; its latency is paid on every trading decision | Decode and book update on the hot path, with measured latency |
| Backtesting and research | Replays recorded feeds through the same code to simulate strategies and build datasets; replay speed limits experiments per day | Full-day replay with measured throughput |
| Thread handoff | Passes normalized events from a feed thread to strategy threads without locks | The SPSC ring buffer |

What production adds and this project leaves out: multiple exchanges and protocols, packet loss and gap recovery, A/B feed arbitration, kernel-bypass networking, and often FPGAs. The honest framing in an interview is a small, measured version of core trading infrastructure, built to show understanding of where the nanoseconds go.

## Architecture

The pipeline has four stages (file, parser, queue, book builder) and runs in two modes selected by a CLI flag: threaded and inline.

&#91;embedded content: pipeline · 4 stages, 2 threads, inline bypass\]

In threaded mode the parser and the book builder run on separate pinned cores and share only the ring buffer. In inline mode the parser calls the book update directly on one thread. Inline was expected to be faster for file replay, but threaded measured 15% faster (`PERF_LOG.md` §4).

- **Shared state**: none besides the queue's two indices and its slots. Books and the order table are owned by the book thread.
- **Backpressure**: when the ring is full the parser spins. Dropping events is never allowed, since a single lost message corrupts the book for the rest of the day.
- **Shutdown**: when the parser finishes, it sets an atomic `done` flag with release ordering. The book thread drains the ring until it is empty and the flag is set, then prints the summary and histograms. No end-of-stream event is needed.
- **Compile-time wiring**: parser, book type, and sink are template parameters, so both modes and both book implementations share one code path with no virtual calls.

## ITCH 5.0 parser

The parser walks an mmap'd file and turns each ITCH message into a fixed-size normalized event with no copies and no allocation. The field layouts were checked against the official ITCH 5.0 spec PDF (`docs/ITCH50_REFERENCE.md`). Per-type message counts on the full day match an independent Python count exactly.

Format facts the design relies on:

- Messages are binary, big-endian, and fixed-length per type
- In the downloadable sample files, each message is prefixed by a 2-byte big-endian length
- Every message starts with a 1-byte type, 2-byte stock locate, 2-byte tracking number, and 6-byte timestamp (nanoseconds since midnight)
- Prices are 4-byte integers with 4 implied decimal places, so the book never touches floating point

Messages handled:

| Type | Meaning | Book action |
| --- | --- | --- |
| R | Stock directory | Sent to the book as a `Symbol` event; FastBook reserves that locate's level vectors |
| S | System event | Mark start and end of trading |
| A, F | Add order (F carries an MPID) | Insert order |
| E, C | Order executed (C with a price) | Reduce or remove order |
| X | Order cancel (partial) | Reduce order |
| D | Order delete | Remove order |
| U | Order replace | Remove old ref, insert new ref |

All other types are skipped using the length prefix.

Design choices:

- **Input**: `mmap` with `MAP_POPULATE` and `madvise(MADV_SEQUENTIAL)`. The file is read-only, so the parser is a pointer moving through memory.
- **Field decoding**: `memcpy` into an integer, then `std::byteswap` (C++23) or `__builtin_bswap`. Casting the buffer to a packed struct is rejected because it is an alignment and strict-aliasing hazard, and the compiler emits the same `movbe` or `bswap` either way.
- **Dispatch**: a `switch` on the type byte, which compiles to a jump table. The handler is a template parameter, not a virtual interface, so the book update can inline into the parse loop.
- **Output**: a 32-byte POD event `{order_ref, new_ref, qty, price, index, locate, type, side}`, ordered largest field first so there is no padding. `type` is an `enum class EventType : uint8_t` (`Invalid`, `Add`, `Execute`, `Cancel`, `Delete`, `Replace`, `Symbol`). `Symbol` carries stock-directory entries through the queue, so only the book thread ever touches the book. `side` is an `enum class Side : uint8_t`. The ITCH variants collapse in the parser: `A` and `F` become `Add`, `E` and `C` become `Execute`. `index` is the message's position in the file, assigned by the parser, and is used to report differential-test mismatches. The ITCH timestamp is not carried, because the book does not need it. This is what crosses the queue in threaded mode.

## Order book design

Each symbol's book is an order table keyed by order reference plus two sorted sides of aggregated price levels, and it ships in two implementations behind one interface: a naive baseline and an optimized version.

**Baseline (`BaselineBook`)**: `std::unordered_map<ref, Order>` for orders and `std::map<price, Level>` per side. It takes an hour to write, is obviously correct, and is the "before" number for every optimization.

**Optimized (`FastBook`)**:

- **Book lookup**: a flat vector of books indexed by stock locate. Locates are small dense integers, so finding a symbol's book is one array index with no hashing.
- **Order table**: one global open-addressing hash table (linear probing, power-of-two capacity, preallocated) from order ref to a 24-byte `Order {ref, price, qty, locate, side}`. One table for all symbols works because ITCH order refs are unique across the day.
- **Price levels**: a contiguous sorted `std::vector` of 16-byte levels `{key, order_count, total_qty}` per side with the best price at the back. The key is the price for bids and `~price` for asks, so ascending key order puts the best level at the back on both sides and one code path serves both. Most activity happens near the top of the book, so a linear scan from the back usually ends within a few elements and inserts shift very little memory.
- **Aggregated levels only**: a level stores total quantity and order count, not a FIFO queue of orders. Rebuilding displayed depth does not need queue order, and dropping it removes a pointer chase per update.

| Operation | Baseline | Optimized |
| --- | --- | --- |
| Add order | Hash insert + O(log L) tree walk | Hash insert + short scan from the back |
| Execute or cancel | Hash lookup + O(log L) | Hash lookup + short scan |
| Delete | Hash erase + O(log L), may free a node | Hash erase + scan, may shift the vector |
| Replace | Delete + add | Delete + add |
| Best bid or ask | O(1) via `begin()` | O(1) via `back()` |

L is the number of price levels on one side.

Alternatives considered for price levels:

- **Flat array indexed by price tick**: true O(1), but with thousands of symbols and wide price ranges it needs a sliding window per book to bound memory. Worth trying as a third variant if time allows.
- **B-tree or skip list**: better worst case than the sorted vector, but the worst case (deep-book inserts) is rare in this workload. Measure before adding.

Invariants checked in debug builds: a level's total equals the sum of its orders, no level has zero quantity, and every executed or cancelled ref exists. The book is not asserted to be uncrossed, because bid and ask can lock or cross outside continuous trading.

## SPSC ring buffer

The queue is a bounded, wait-free, single-producer single-consumer ring of 32-byte events, used to hand events from the parser thread to the book thread.

The prediction was that, for file replay, the queue would make the pipeline slower than running parser and book inline on one thread, because it adds cross-core cache traffic and removes inlining. The measurement says otherwise: with FastBook, threaded mode is 15% faster. The unverified hypothesis is that the parser streams 10 GiB through the caches and evicts the book's working set when both run on one core (`PERF_LOG.md` §4). The queue is in the design because it models the feed-thread to strategy-thread split of a live system, and the repo reports both modes side by side.

Design:

- **Storage**: a power-of-two array allocated once, indexed with `idx & (capacity - 1)`.
- **Indices**: `std::atomic<uint64_t>` head (consumer-owned) and tail (producer-owned), each on its own cache line via `alignas(64)` to prevent false sharing (`std::hardware_destructive_interference_size` is avoided because GCC warns that its value can differ between compiler flags).
- **Memory ordering**: each side loads its own index with `relaxed`, loads the other side's index with `acquire`, and publishes with `release`. `seq_cst` is not needed because there is a single writer per index and no ordering between the two indices is required.
- **Cached indices**: the producer keeps a local copy of head and only reloads the atomic when the ring looks full; the consumer does the same with tail. This removes most cross-core cache line transfers on the fast path.
- **Batching**: `try_pop_n` drains up to N events per call so the consumer touches the shared tail once per batch.
- **Waiting**: busy spin with `_mm_pause`, no blocking or futex. Both threads are pinned to separate physical cores.

Comparison point for the benchmark: the inline single-thread mode. Comparisons against a `std::mutex` plus `std::deque` queue and against `boost::lockfree::spsc_queue` were left out of scope.

## Memory management

The order table, the ring buffer and the histograms are sized and allocated before the first message is processed. Price-level vectors are reserved per symbol and may grow; the growth is counted and reported.

- **Order table**: one allocation sized from a configured upper bound on live orders (default 2²² orders, so 2²³ slots), kept below 50% load. Measured: it never rehashes during the full day.
- **Price levels**: each side's vector reserves 64 levels when the symbol appears. Growth past that is allowed but counted. Measured: 4,103 growth events in the full day. Reserving 256 levels cuts growth to 291 events, but changed neither throughput nor p99 (`PERF_LOG.md` §6), so 64 stays. Truly zero growth would need 4,096 levels per side for every symbol, about 1.1 GB.
- **Ring buffer**: allocated once.
- **Huge pages**: the order table is the largest random-access structure, so it is a candidate for `madvise(MADV_HUGEPAGE)` to cut TLB misses. Treat this as an experiment with a measured result, not a default.

A standalone memory pool is not needed in the optimized design, because orders live inline in the hash table. A third baseline configuration, backed by a `std::pmr` pool, would separate the allocator's effect from the layout's. It was left out of scope.

Verification: instead of counting calls with a global `operator new` override, FastBook counts its own growth events (table rehashes and level-vector growth), and `replay` prints both.

## Benchmarking methodology

The repo reports two headline numbers, end-to-end throughput and per-message latency percentiles, each for every configuration, with the method written down next to the result.

| Metric | How it is measured |
| --- | --- |
| Throughput (msgs/sec) | Wall-clock time for a full-day replay with the file already in page cache, median of at least 5 runs |
| Book update latency (p50, p99, p99.9) | `rdtsc` before and after each book update, recorded into a preallocated histogram, converted to ns with a calibrated TSC frequency |
| Queue latency | Not measured |
| Hardware counters | Not measured: `perf` counters are unavailable under WSL2 |

Configurations compared: parse only, baseline inline and threaded, and optimized inline and threaded.

Rules that keep the numbers defensible:

- Build with `-O3 -march=native`, and state the compiler version, CPU model, and kernel in the README
- Pin threads with `pthread_setaffinity_np` (`--cpus A,B`). WSL2 does not expose the CPU governor. Instead, every comparison between two builds interleaves their runs, because the machine drifts by about 5% over an hour
- Warm up before measuring, and exclude the mmap page-in from timed regions
- Report percentiles, never the mean alone. Timing overhead of `rdtsc` itself (tens of cycles) is measured and stated
- Keep latency instrumentation behind a compile-time flag, so throughput runs do not pay for it
- Use a full production-day sample file from NASDAQ's public ITCH sample directory, and name the exact file

Profiling loop for each optimization: `perf record` to find the hotspot, a hypothesis, a change, and a rerun. Each step goes into a short `PERF_LOG.md` with before and after numbers. That log is the source material for interview answers.

## Testing and correctness

Correctness rests on differential testing: the optimized book must match the baseline book exactly on real data, and the baseline is simple enough to trust by reading.

- **Unit tests** (GoogleTest or Catch2): each message type against a hand-built book, parser decoding of hand-encoded byte arrays, queue wraparound and full or empty edges.
- **Differential test**: replay the same file through `BaselineBook` and `FastBook`, and compare best bid, best ask, and top 5 levels for every symbol every N messages and at end of day. Any mismatch prints the message index for replay.
- **Property test for the queue**: producer pushes a known sequence from one thread, consumer checks it arrives complete and in order, 20M items with randomized batch sizes. Under TSan, a deliberately weakened copy of the queue is reported as a race, which confirms the test can catch one.
- **Sanitizers in CI**: ASan and UBSan on the full unit and differential suites, TSan on the queue tests. Lock-free code that passes tests but fails TSan is treated as broken.
- **Fuzzing (not done)**: libFuzzer on the parser. Instead, unit tests cut a message at every possible length and check that it is reported as truncated.

Generated code gets the same treatment as hand-written code: nothing merges without passing the differential test and sanitizers.

## Repo layout and tooling

The core is header-only under `include/`, with thin executables for replay and benchmarks.

```
itch-book/
  include/itchbook/
    itch_messages.hpp    # field offsets, sizes, decode helpers
    parser.hpp           # mmap reader + templated dispatch
    event.hpp            # 32-byte normalized event
    baseline_book.hpp
    fast_book.hpp
    flat_hash.hpp        # open-addressing order table
    spsc_queue.hpp
    histogram.hpp        # TSC timing and latency histogram
    level_probe.hpp      # level-depth measurement hook for FastBook
    book_common.hpp      # Level, BookStats, BookHandler
    mapped_file.hpp      # RAII mmap
  apps/
    replay.cpp           # CLI: file, mode, book type; latency table in release-latency
    book_stats.cpp       # level-depth distribution
  tests/
  scripts/               # run_bench.sh, download_sample.sh
  PERF_LOG.md
  README.md              # results table, method, hardware
  CMakeLists.txt
```

Tooling: CMake with presets for release, ASan+UBSan, and TSan; GCC or Clang with C++20 (C++23 if `std::byteswap` is used); clang-format; GitHub Actions running tests and sanitizers on every push. The README leads with the results table, since a reviewer gives the repo about 30 seconds.

## Milestones

The work splits into six stages totalling roughly 6 to 7.5 focused days (estimate), and the repo is CV-ready after stage 4.

| Stage | Deliverable | Write by hand | Safe to generate | Effort |
| --- | --- | --- | --- | --- |
| 1. Skeleton | CMake presets, CI, sample download script, empty tests | Nothing | All of it | 0.5 day |
| 2. Parser | Decode all handled types, message-count summary matching the file | Decode helpers and dispatch loop | Per-message field tables (then check against the spec) | 1 day |
| 3. Baseline book | `BaselineBook`, unit tests, first full-day replay and throughput number | Book update logic | Test cases, CLI | 1 day |
| 4. Optimized book | `flat_hash`, `FastBook`, differential test passing, results table in README | All of it | Differential test harness | 1.5 to 2 days |
| 5. Queue and threaded mode | `spsc_queue`, TSan clean, queue comparison benchmark | All of it | Benchmark harness, mutex queue baseline | 1 day |
| 6. Profiling pass | `PERF_LOG.md` with at least 3 measured optimizations, final numbers | All of it | Plot scripts | 1 to 2 days |

The hand-written column is the hot path: these are the parts an interviewer will ask about, and where generated code is most likely to hide undefined behaviour. Stage 6 has the highest interview value per hour and is the one most often skipped.

## Open decisions

Five choices need an answer before implementation starts; each has a recommended default.

1. **Add a matching engine mode?** ITCH replay only rebuilds the book and never matches orders. A matching engine needs FIFO queues per level and a synthetic order generator, about 1 to 2 extra days. Recommendation: skip for v1, and add later only if the CV line needs the words "matching engine".
2. **Aggregated levels or per-order FIFO?** Aggregated is simpler and faster. FIFO (intrusive list per level) enables queue-position estimates, which is a real research use. Recommendation: aggregated for v1.
3. **Sorted vector or tick-indexed array for levels?** Recommendation: sorted vector first, tick array as a stage 6 experiment with a measured comparison.
4. **C++20 or C++23?** C++23 gives `std::byteswap` and `std::expected` but needs a recent compiler. Recommendation: C++20 with `__builtin_bswap`, to keep the build portable across reviewers' machines.
5. **How much time?** If the budget is one weekend, cut stage 5 and ship stages 1 to 4 plus a short stage 6. The queue is the most replaceable part; the measured before and after on the book is not.

Known risks:

- Field offsets recalled from memory are wrong somewhere. Mitigation: verify every offset against the spec PDF in stage 2, and check per-type message counts against the file's totals.
- The benchmark machine is a laptop with frequency scaling. Mitigation: state the hardware plainly and report ratios between configurations, which transfer better than absolute nanoseconds.
- Sample file size (several GB uncompressed, approximate) exceeds available RAM. Mitigation: develop on the first N million messages, and run the full day once for the headline number.
