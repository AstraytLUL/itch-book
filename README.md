# itch-book

A C++20 feed handler and limit order book for NASDAQ TotalView-ITCH 5.0. It replays a full trading day (368M messages), rebuilds the book for every symbol, and reports throughput and per-update latency.

## Results

All numbers below are for the full day `01302019.NASDAQ_ITCH50`: 368,366,634 messages, 10.5 GiB.

| Configuration | Throughput | p50 | p99 | p99.9 |
| --- | --- | --- | --- | --- |
| Parse only | 137.6 M msgs/s | | | |
| Baseline (`std::unordered_map` + `std::map`), inline | 5.0 M msgs/s | 232 ns | 961 ns | 1,399 ns |
| Baseline, threaded | 5.1 M msgs/s | | | |
| **FastBook, inline** | 14.4 M msgs/s | **115 ns** | **331 ns** | 532 ns |
| **FastBook, threaded (SPSC queue)** | **16.9 M msgs/s** | 119 ns | 335 ns | 475 ns |

- **Correctness.** The differential test replays the whole day through both books, and they agree after every event. Both books report 0 anomalies and 0 open orders at the end of the day.
- **Throughput.** Wall-clock time of the plain `release` build, median of 5 runs, with the file already in page cache.
- **Latency.** Time per book update, from fenced `rdtsc`/`rdtscp` reads in the `release-latency` build, over all 363M book updates. The timing itself adds about 11 ns, which is included. This is the latency of one isolated update; see [PERF_LOG.md §5](PERF_LOG.md#5-per-update-latency).
- **Memory.** The order table, the queue and the histograms are allocated before the replay starts. The order table never rehashes during the day. Price-level vectors are the one exception: they grow on demand, 4,103 times in the day. Reserving more levels made no measurable difference to throughput or tail latency ([§6](PERF_LOG.md#6-reserving-more-price-levels-a-negative-result)).

**Hardware:** Intel i7-14700KF; WSL2, kernel 6.18; GCC 12.3 with `-O3 -march=native`. Threads are pinned to CPUs 2 and 4.

How each number was obtained, including the cases where my predictions were wrong, is in [PERF_LOG.md](PERF_LOG.md). The design is in [docs/DESIGN.md](docs/DESIGN.md).

## How it works

```
mmap'd file ─▶ parser ─▶ 32-byte Event ─▶ [ SPSC ring, threaded mode ] ─▶ order book
                     └──────────────── direct call, inline mode ─────────────▶
```

- **Parser** (`parser.hpp`): reads the 2-byte length-prefixed messages with bounds checks and decodes the big-endian fields with `memcpy` + `bswap`. Each message becomes one normalized `Event`. The handler is a template parameter, so the book update inlines into the parse loop.
- **BaselineBook**: `std::unordered_map` for orders, `std::map` for each side's price levels. It is the reference implementation for the differential test.
- **FastBook**:
  - **Books:** one per stock locate, found by array index.
  - **Orders:** one open-addressing table for all symbols, with linear probing, Fibonacci hashing and backward-shift deletion.
  - **Price levels:** a sorted vector per side with the best level at the back. Asks are stored under `~price`, so bids and asks share one code path.
  - **Why a sorted vector works:** 45% of level operations land on the best level and 99% within 72 levels of it ([§3](PERF_LOG.md#3-is-a-sorted-vector-safe-measure-how-deep-updates-land)).
- **SpscQueue**: a lock-free ring with acquire/release ordering, the head and tail on separate cache lines, cached copies of the other side's index, and batched pops.

## Build and test

Requires CMake 3.21 or later, Ninja, and GCC 12 or later or Clang 15 or later.

```sh
scripts/test.sh debug          # configure, build and run the tests (also: release, asan, tsan)
cmake --preset release && cmake --build --preset release                   # throughput build
cmake --preset release-latency && cmake --build --preset release-latency   # adds rdtsc timing
```

CI runs the tests under GCC 14 and Clang 18, in debug, release, ASan+UBSan and TSan builds, and also runs a `clang-format` check.

## Run

```sh
scripts/download_sample.sh --decompress   # into data/, about 10 GB uncompressed
./build/release/replay data/01302019.NASDAQ_ITCH50 --book fast --mode threaded --cpus 2,4
./build/release-latency/replay data/01302019.NASDAQ_ITCH50 --book fast   # latency table
./build/release/book_stats data/01302019.NASDAQ_ITCH50                   # level-depth distribution
scripts/run_bench.sh data/01302019.NASDAQ_ITCH50 5 2,4                   # medians of every configuration
ITCHBOOK_SAMPLE=data/01302019.NASDAQ_ITCH50 ITCHBOOK_SAMPLE_MB=0 ctest --preset release -R Differential
```

`ITCHBOOK_SAMPLE_MB` limits the differential test to the first N MB of the file. The default is 500; 0 means the whole file.

## Layout

```
include/itchbook/   header-only core: messages, parser, event, books, flat hash, SPSC queue, histograms
apps/               replay (throughput and latency), book_stats (level-depth distribution)
tests/              unit tests, the differential test against the baseline, and queue concurrency tests
scripts/            test runner, benchmark runner, sample download
docs/               design doc, ITCH 5.0 field reference
```

## Future work

These were deliberately left out of scope:
- **A `std::pmr` pooled baseline**, which would separate the allocator's effect from the layout's.
- **Queue comparisons** against `std::mutex` with `std::deque`, and against `boost::lockfree`.
- **Other price-level structures**: tick-indexed arrays or a B-tree.
- **Huge pages** for the order table.
- **`perf stat` counters**, to test the hypothesis for why threaded mode beats inline ([§4](PERF_LOG.md#4-threaded-is-faster-than-inline-the-design-doc-predicted-the-opposite)).
- **A matching engine and parser fuzzing.**
