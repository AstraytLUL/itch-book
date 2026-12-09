# itch-book

C++20 NASDAQ TotalView-ITCH 5.0 feed handler and limit order book. Replays a full
trading day, rebuilds the book for every symbol, and reports throughput and
per-message latency.

> Status: stage 1 (skeleton). Numbers below are filled in when measured.

## Results

| Configuration | Throughput (M msgs/s) | p50 (ns) | p99 (ns) | p99.9 (ns) |
| --- | --- | --- | --- | --- |
| Baseline (`std::map` + `std::unordered_map`) | – | – | – | – |
| Baseline + `std::pmr` pool | – | – | – | – |
| FastBook, inline | – | – | – | – |
| FastBook, threaded (SPSC) | – | – | – | – |

**Input:** `TBD` (exact NASDAQ sample file name, message count)
**Hardware:** `TBD` (CPU model, cores, governor) · **Kernel:** `TBD` · **Compiler:** `TBD`

Method: see [Benchmarking methodology](docs/DESIGN.md#benchmarking-methodology).
Optimization history: [PERF_LOG.md](PERF_LOG.md).

## Build

Requires CMake ≥ 3.21, Ninja, and GCC ≥ 12 or Clang ≥ 16.

```sh
cmake --preset release && cmake --build --preset release   # -O3 -march=native
cmake --preset debug   && cmake --build --preset debug && ctest --preset debug
cmake --preset asan    && cmake --build --preset asan  && ctest --preset asan    # ASan+UBSan
cmake --preset tsan    && cmake --build --preset tsan  && ctest --preset tsan    # queue tests
```

`release-latency` enables the `rdtsc` instrumentation (`ITCHBOOK_LATENCY`); plain
`release` is used for throughput so it does not pay for timing.

## Data

```sh
scripts/download_sample.sh --decompress     # into data/, several GB
./build/release/replay data/01302019.NASDAQ_ITCH50 --mode inline --book fast
```

Set `ITCHBOOK_SAMPLE=/path/to/file` to enable the differential test.

## Layout

```
include/itchbook/   header-only core (parser, books, flat hash, SPSC queue, histogram)
apps/               replay CLI, queue benchmark
tests/              GoogleTest unit, differential and concurrency tests
scripts/            sample download, benchmark runner
docs/DESIGN.md      design doc
```
