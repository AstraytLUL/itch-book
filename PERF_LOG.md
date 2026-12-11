# Performance log

Each entry follows the same steps: what was measured, the hypothesis, the change, the numbers before and after, and the verdict. Some entries are negative results, where a change I expected to matter turned out not to.

Every entry uses this setup:
- **Input:** the full day `01302019.NASDAQ_ITCH50`, 368,366,634 messages (10.5 GiB).
- **Machine:** i7-14700KF, WSL2 (kernel 6.18), GCC 12.3, built with `-O3 -march=native`.
- **Pinning:** threads are pinned to CPUs 2 and 4 with `--cpus 2,4`.
- **Timing:** wall-clock time, with the file already in page cache.

Ratios between configurations carry over to other machines better than absolute times do. When two builds are compared, their runs are interleaved back to back (A, B, A, B, …). This machine drifts by about 5% over an hour, so a number measured an hour earlier is not a valid baseline.

## 1. Baseline book (reference point)

The reference is `BaselineBook`: `std::unordered_map` for orders, `std::map` for each side's price levels.

| Configuration | Median of 5 | Throughput |
| --- | --- | --- |
| Parse only (`--book count`) | 2.68 s | 137.6 M msgs/s |
| Baseline, inline | 74.35 s | 5.0 M msgs/s |
| Baseline, threaded | 72.67 s | 5.1 M msgs/s |

Parsing alone takes 3.6% of the baseline's time, so the book is the only thing worth optimizing.

## 2. Flat order table and sorted level vectors (`FastBook`)

**Hypothesis.** Every baseline update makes two chains of dependent loads:
- **Order lookup:** hash bucket → node → order.
- **Level lookup:** a walk down a red-black tree.

The order table holds up to about 4M live orders, far more than the 33 MB L3 can cache. A random lookup therefore misses cache at each step of the chain.

**Change.** Two data-structure changes:
- **Order table:** one open-addressing table with linear probing and 24-byte entries stored inline, preallocated at 2²³ slots (under 50% load). One lookup is one cache miss, plus a probe of adjacent slots that are usually on the same cache line.
- **Price levels:** a sorted `std::vector` per side, with the best price at the back.

**Result** (medians of 5):

| | Baseline | FastBook | Speedup |
| --- | --- | --- | --- |
| Inline | 74.35 s | 25.65 s | 2.9× |
| Threaded | 72.67 s | 21.79 s | 3.3× |

`test_differential` replays the full day through both books, and they agree after every event.

**Microbenchmark of the order table alone** (4M entries, random keys, per operation):

| Operation | `unordered_map` | Flat table |
| --- | --- | --- |
| Insert | 26.9 ns | 11.8 ns |
| Lookup | 18.0 ns | 8.3 ns |
| Erase + insert, random order | 170 ns | 40 ns |
| Erase + insert, sequential order | 1× | 0.3× the speed |

The sequential-order case shows that the gain comes from memory access patterns, not from the hash function:
- libstdc++'s `std::hash<uint64_t>` is the identity function, so sequential keys land in sequential buckets.
- Sequential buckets give `unordered_map` perfect locality, and in that case it wins.
- ITCH order refs are not accessed in order on a real day, so the random-order row is the one that matches the workload.

**Verdict.** Kept.

## 3. Is a sorted vector safe? Measure how deep updates land

**Concern.** Inserting into or erasing from a sorted vector is O(L) in the number of levels L. A side has as many as 3,143 levels on this day.

**Measurement.** `apps/book_stats` runs `BasicFastBook<DepthHistogram>`. For each of the 390M level operations it records d, the number of better levels on that side. d is both the length of the scan from the back and the number of elements an insert or erase shifts.

| Operation | Mean d | p50 | p90 | p99 | p99.9 | Max |
| --- | --- | --- | --- | --- | --- | --- |
| Add to existing level | 4.95 | 0 | 8 | 50 | 633 | 3094 |
| Add new level | 10.86 | 2 | 26 | 130 | 370 | 3010 |
| Reduce, level kept | 3.90 | 1 | 8 | 43 | 290 | 3092 |
| Reduce, level removed | 10.39 | 3 | 26 | 120 | 331 | 2853 |
| **All 390,340,961** | 6.29 | 1 | 13 | 72 | 359 | 3094 |

In 45% of operations d = 0 (the top of the book), and in 71%, d ≤ 3. Elements are 16 bytes, so the p99 case shifts 72 × 16 bytes, about 18 cache lines, and that memory is contiguous. The worst case is real, but rare enough that it does not show up in the latency tail (entry 5).

**Verdict.** The sorted vector stays. A B-tree or a tick-indexed array would only pay off if the p99.9 tail mattered more than it does here.

**Cost of the measurement itself.** `NoLevelProbe` is an empty type stored with `[[no_unique_address]]`, so `FastBook` has the same size and the same code as before the probe existed. Interleaved A/B runs, 3 each:

| Build | Run 1 | Run 2 | Run 3 |
| --- | --- | --- | --- |
| Before the probe | 26.57 s | 27.03 s | 27.02 s |
| With the probe | 26.67 s | 26.61 s | 26.61 s |

The probe costs nothing measurable.

## 4. Threaded is faster than inline (the design doc predicted the opposite)

**Prediction** (`docs/DESIGN.md`). Inline mode should win for file replay, because the queue adds traffic between cores and prevents the book update from inlining into the parse loop.

**Measured.** FastBook threaded is 21.79 s and inline is 25.65 s, so threaded is 15% faster. For the baseline book the two modes are within 2%.

**Hypothesis (not verified).** The two threads overlap their work, and the overlap gains more than the queue costs:
- Parsing alone takes 2.68 s.
- If parsing and book updates simply added up, the threaded book thread would need 25.65 − 2.68 ≈ 23.0 s. It needs 21.8 s.
- One explanation: the parser streams 10.5 GiB through the caches, which evicts the book's hot data. In threaded mode the parser runs on another core and evicts less from the book core's L1 and L2.
- It is not the queue's own cost: the queue pops batches of 64, so it publishes its index only once per 64 events.

The hypothesis predicts L2 misses per message on the book core, and `perf stat` per thread would measure that. It is not done because `perf` counters are not available under WSL2.

**Verdict.** The design doc was wrong. The README reports both modes, and threaded is the headline number.

## 5. Per-update latency

**Change.** In the `release-latency` build (`ITCHBOOK_LATENCY=1`), every `book.apply` sits between fenced timestamp reads:
- `lfence; rdtsc; lfence` before the update,
- `rdtscp; lfence` after it.

Each measurement goes into a preallocated histogram, one per event type, with an exact count for every cycle value. Cycles are converted to nanoseconds with the TSC frequency, calibrated against `steady_clock`. The calibration takes the median of 5 windows of 100 ms each (see the second gotcha below). An empty pair of timestamp reads costs 39 cycles (11 ns), and that cost is included in the numbers below.

**Results, FastBook, full day** (inline mode):

| Event | Count | p50 | p90 | p99 | p99.9 | p99.99 |
| --- | --- | --- | --- | --- | --- | --- |
| Add | 164.7 M | 113 ns | 162 | 267 | 500 | 12.0 µs |
| Execute | 8.3 M | 110 ns | 187 | 298 | 415 | 10.2 µs |
| Cancel | 4.7 M | 53 ns | 156 | 275 | 443 | 6.6 µs |
| Delete | 158.3 M | 114 ns | 198 | 312 | 448 | 9.7 µs |
| Replace | 27.2 M | 201 ns | 313 | 461 | 802 | 12.5 µs |
| **All** | 363.1 M | **115 ns** | 204 | **331** | 532 | 12.0 µs |

The baseline book on the same run is 232 ns at p50, 961 ns at p99 and 1,399 ns at p99.9. FastBook's p99 is 2.9× better.

How to read these numbers:
- **This is the latency of one isolated update.** The fences stop the CPU from overlapping consecutive updates. Without timing, the replay averages 72 ns per message including the parse, which is less than the 127 ns timed mean. The difference is that overlap.
- **The p99.99 tail of about 10 µs is the environment, not the book.** It appears for every event type, cancels included, and cancels do almost nothing. Timer interrupts and the hypervisor under WSL2 are the likely cause. The structure itself produces at most the p99.9 tail.

**Two gotchas found while building this:**

1. **An unrelated edit cost 20% because of inlining.** The plain release build compiles the timing code out, yet adding it to `replay.cpp` took the full day from 26.1 s to 31.3 s. The new code added call sites for `FastBook::apply`. GCC's inliner then emitted `apply` as a separate function instead of inlining it into the parse loop (`nm` showed the out-of-line symbol). `apply` is now `[[gnu::always_inline]]`. Interleaved A/B, medians of 3:

   | Mode | Before the edit | With always_inline |
   | --- | --- | --- |
   | Inline | 26.00 s | 26.09 s |
   | Threaded | 21.40 s | 21.62 s |

   **Lesson:** a hot path that depends on an inlining decision can lose that decision to an edit somewhere else.
2. **A single TSC calibration can be badly off.** One 200 ms window read 3.371 GHz, while every other run read 3.606 GHz, which would make every latency figure 7% wrong. The calibration now takes the median of 5 windows. Checked against the Windows host clock, the TSC really runs at about 3.606 GHz. The kernel's boot message reports 3417.6 MHz, so the kernel's figure is the one that is wrong.

## 6. Reserving more price levels: a negative result

**Concern.** Each side reserves 64 levels when a symbol appears. Any side deeper than that makes the vector grow on the hot path, which is a heap allocation and a copy. Growth events counted over the full day:

| Levels reserved per side | Growth events per day | Memory reserved (8,714 symbols × 2 sides × 16 B) |
| --- | --- | --- |
| 64 | 4,103 | 18 MB |
| 128 | 1,117 | 36 MB |
| 256 | 291 | 71 MB |
| 512 | 91 | 143 MB |
| 4,096 (zero growth) | 0 | 1.1 GB |

**Experiment.** Reserve 256 instead of 64, compared with interleaved runs:

| Reserved | Throughput (median of 3) | p50 | p99 | p99.9 | Max (2 runs) |
| --- | --- | --- | --- | --- | --- |
| 64 | 25.29 s | 112–113 ns | 317–318 | 492–504 | 1.9–2.7 ms |
| 256 | 25.63 s | 113 ns | 323–325 | 500 | 0.42–0.46 ms |

No difference in throughput, and none at p99 or p99.9. The maximum may improve, but it is a single event and two runs are not enough to tell.

**Verdict.** Reverted; 64 stays. In about 1 of every 90,000 updates, a vector grows, and the time spent on it does not show up in any measurement.

What is preallocated:
- the order table, which never rehashes during the day;
- the queue;
- the latency histograms.

Price levels are the one exception: they grow on demand, and the growth is counted.

## Not done (out of scope)

- A `std::pmr` pooled baseline, which would separate the effect of the allocator from the effect of layout.
- Benchmarking the queue against `std::mutex` and `std::deque`.
- Tick-indexed price levels, or a B-tree.
- Huge pages for the order table.
- Hardware counters (`perf stat`), which are not available under WSL2.
