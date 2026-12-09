# Performance log

One entry per optimization: `perf record` → hypothesis → change → rerun.
Ratios between configurations matter more than absolute numbers (see README for hardware).

## Template

### N. <short title> (YYYY-MM-DD)

- **Hotspot:** what `perf record` / `perf stat` showed
- **Hypothesis:** why it is slow
- **Change:** what was done (commit)
- **Before:** throughput, p50/p99/p99.9, cache misses, branch misses, IPC
- **After:** same metrics
- **Verdict:** kept / reverted, and why
