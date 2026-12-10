# ITCH Order Book Replay Engine: Design Doc

Dec 9, 2026 · @Astrayt

## Summary and goals

The project is a C++20 engine that replays a full day of NASDAQ TotalView-ITCH 5.0 market data, rebuilds the limit order book for every symbol, and reports throughput and per-message latency.

Target CV line: "C++20 ITCH 5.0 feed handler and order book: replays a full trading day at N M msgs/sec, p99 book update X ns, lock-free SPSC handoff, zero heap allocation on the hot path." N and X are measured at the end, not chosen in advance.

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

In threaded mode the parser and the book builder run on separate pinned cores and share only the ring buffer. In inline mode the parser calls the book update directly on one thread, which is the faster configuration for file replay and the reference point for what the queue costs.

- **Shared state**: none besides the queue's two indices and its slots. Books and the order table are owned by the book thread.
- **Backpressure**: when the ring is full the parser spins. Dropping events is never allowed, since a single lost message corrupts the book for the rest of the day.
- **Shutdown**: the parser pushes an end-of-stream event; the book thread drains the ring, then prints the summary and histograms.
- **Compile-time wiring**: parser, book type, and sink are template parameters, so both modes and both book implementations share one code path with no virtual calls.

## ITCH 5.0 parser

The parser walks an mmap'd file and turns each ITCH message into a fixed-size normalized event with no copies and no allocation. Field layouts below are from memory and must be checked against the official ITCH 5.0 spec PDF before coding.

Format facts the design relies on:

- Messages are binary, big-endian, and fixed-length per type
- In the downloadable sample files, each message is prefixed by a 2-byte big-endian length
- Every message starts with a 1-byte type, 2-byte stock locate, 2-byte tracking number, and 6-byte timestamp (nanoseconds since midnight)
- Prices are 4-byte integers with 4 implied decimal places, so the book never touches floating point

Messages handled:

| Type | Meaning | Book action |
| --- | --- | --- |
| R | Stock directory | Map stock locate to symbol |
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
- **Output**: a 32-byte POD event `{order_ref, new_ref, qty, price, index, locate, type, side}`, ordered largest field first so there is no padding. `type` is an `enum class EventType : uint8_t` (`Invalid`, `Add`, `Execute`, `Cancel`, `Delete`, `Replace`) and `side` is an `enum class Side : uint8_t`. The ITCH variants collapse in the parser: `A` and `F` become `Add`, `E` and `C` become `Execute`. `index` is the message's position in the file, assigned by the parser, and is used to report differential-test mismatches. The ITCH timestamp is not carried, because the book does not need it. This is what crosses the queue in threaded mode.

## Order book design

Each symbol's book is an order table keyed by order reference plus two sorted sides of aggregated price levels, and it ships in two implementations behind one interface: a naive baseline and an optimized version.

**Baseline (`BaselineBook`)**: `std::unordered_map<ref, Order>` for orders and `std::map<price, Level>` per side. It takes an hour to write, is obviously correct, and is the "before" number for every optimization.

**Optimized (`FastBook`)**:

- **Book lookup**: a flat vector of books indexed by stock locate. Locates are small dense integers, so finding a symbol's book is one array index with no hashing.
- **Order table**: one global open-addressing hash table (linear probing, power-of-two capacity, preallocated) from order ref to a 24-byte `Order {ref, price, qty, locate, side}`. One table for all symbols works because ITCH order refs are unique across the day.
- **Price levels**: a contiguous sorted `std::vector<Level {price, total_qty, order_count}>` per side with the best price at the back. Most activity happens near the top of the book, so a linear scan from the back usually ends within a few elements and inserts shift very little memory.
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

For file replay, the queue makes the pipeline slower than running parser and book inline on one thread, because it adds cross-core cache traffic and removes inlining. It is in the design because it models the feed-thread to strategy-thread split of a live system, and the repo reports both modes side by side. Saying this unprompted in an interview is worth more than a queue that looks free.

Design:

- **Storage**: a power-of-two array allocated once, indexed with `idx & (capacity - 1)`.
- **Indices**: `std::atomic<uint64_t>` head (consumer-owned) and tail (producer-owned), each on its own cache line via `alignas(std::hardware_destructive_interference_size)` to prevent false sharing.
- **Memory ordering**: each side loads its own index with `relaxed`, loads the other side's index with `acquire`, and publishes with `release`. `seq_cst` is not needed because there is a single writer per index and no ordering between the two indices is required.
- **Cached indices**: the producer keeps a local copy of head and only reloads the atomic when the ring looks full; the consumer does the same with tail. This removes most cross-core cache line transfers on the fast path.
- **Batching**: `try_pop_n` drains up to N events per call so the consumer touches the shared tail once per batch.
- **Waiting**: busy spin with `_mm_pause`, no blocking or futex. Both threads are pinned to separate physical cores.

Comparison points for the benchmark: a `std::mutex` plus `std::deque` queue, `boost::lockfree::spsc_queue`, and the inline single-thread mode.

## Memory management

The optimized path performs zero heap allocations after startup: every structure is sized and allocated before the first message is processed.

- **Order table**: one allocation sized from a pre-scan or a configured upper bound on live orders, kept below roughly 50% load. No rehash during replay.
- **Price levels**: each side's vector reserves a fixed capacity up front. Growth past it is allowed but counted, and the count is reported so the "zero allocation" claim is checked, not assumed.
- **Ring buffer**: allocated once.
- **Huge pages**: the order table is the largest random-access structure, so it is a candidate for `madvise(MADV_HUGEPAGE)` to cut TLB misses. Treat this as an experiment with a measured result, not a default.

A standalone memory pool is not needed in the optimized design, because orders live inline in the hash table. To still isolate the allocator effect, the baseline gets a third configuration: the same `std::map` and `std::unordered_map` backed by a `std::pmr` pool resource. That gives three points (malloc, pooled, flat) and shows how much of the gain is allocation and how much is layout.

Verification: a global `operator new` override that counts calls, asserted to be zero between replay start and end in the optimized build.

## Benchmarking methodology

The repo reports two headline numbers, end-to-end throughput and per-message latency percentiles, each for every configuration, with the method written down next to the result.

| Metric | How it is measured |
| --- | --- |
| Throughput (msgs/sec) | Wall-clock time for a full-day replay with the file already in page cache, median of at least 5 runs |
| Book update latency (p50, p99, p99.9) | `rdtsc` before and after each book update, recorded into a preallocated histogram, converted to ns with a calibrated TSC frequency |
| Queue latency | Timestamp at push and at pop, same histogram |
| Hardware counters | `perf stat` for cache misses, branch misses, and instructions per message |

Configurations compared: baseline, baseline with pooled allocator, optimized inline, and optimized threaded with each queue variant.

Rules that keep the numbers defensible:

- Build with `-O3 -march=native`, and state the compiler version, CPU model, and kernel in the README
- Pin threads with `taskset` or `pthread_setaffinity_np`, and set the CPU governor to performance
- Warm up before measuring, and exclude the mmap page-in from timed regions
- Report percentiles, never the mean alone. Timing overhead of `rdtsc` itself (tens of cycles) is measured and stated
- Keep latency instrumentation behind a compile-time flag, so throughput runs do not pay for it
- Use a full production-day sample file from NASDAQ's public ITCH sample directory, and name the exact file

Profiling loop for each optimization: `perf record` to find the hotspot, a hypothesis, a change, and a rerun. Each step goes into a short `PERF_LOG.md` with before and after numbers. That log is the source material for interview answers.

## Testing and correctness

Correctness rests on differential testing: the optimized book must match the baseline book exactly on real data, and the baseline is simple enough to trust by reading.

- **Unit tests** (GoogleTest or Catch2): each message type against a hand-built book, parser decoding of hand-encoded byte arrays, queue wraparound and full or empty edges.
- **Differential test**: replay the same file through `BaselineBook` and `FastBook`, and compare best bid, best ask, and top 5 levels for every symbol every N messages and at end of day. Any mismatch prints the message index for replay.
- **Property test for the queue**: producer pushes a known sequence from one thread, consumer checks it arrives complete and in order, run for billions of items with randomized batch sizes.
- **Sanitizers in CI**: ASan and UBSan on the full unit and differential suites, TSan on the queue tests. Lock-free code that passes tests but fails TSan is treated as broken.
- **Fuzzing (optional)**: libFuzzer on the parser with truncated and corrupted input, to confirm it never reads past the mapped region.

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
    histogram.hpp        # latency recording
  apps/
    replay.cpp           # CLI: file, mode, book type
    bench_queue.cpp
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
