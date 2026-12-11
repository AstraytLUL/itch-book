// Latency measurement: TSC timestamps and a preallocated cycle-count histogram.
//
//  * tsc_start() / tsc_stop() bracket a region with fences so the CPU cannot move the measured
//    work outside the two timestamps (rdtsc alone is not ordered with surrounding instructions).
//  * LatencyHistogram counts every cycle value exactly up to kExactLimit, with one overflow
//    bucket and the true maximum beyond it. The array is allocated in the constructor, so
//    recording never allocates.
//  * calibrate_tsc_ghz() converts cycles to nanoseconds. It relies on an invariant TSC
//    (constant_tsc + nonstop_tsc in /proc/cpuinfo): it ticks at a fixed rate whatever the core
//    clock does.
//
// Design: docs/DESIGN.md, section "Benchmarking methodology".
#pragma once
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>
#include <x86intrin.h>

namespace itchbook {

inline uint64_t tsc_start() {
  _mm_lfence();  // earlier instructions finish before the timestamp is taken
  const uint64_t t = __rdtsc();
  _mm_lfence();  // the measured work does not start before it
  return t;
}

inline uint64_t tsc_stop() {
  unsigned aux;
  const uint64_t t = __rdtscp(&aux);  // waits for the measured work to finish
  _mm_lfence();                       // later instructions do not start before it
  return t;
}

// TSC ticks per nanosecond, measured against steady_clock over `window`.
inline double calibrate_tsc_ghz(std::chrono::milliseconds window = std::chrono::milliseconds(200)) {
  const auto w0 = std::chrono::steady_clock::now();
  const uint64_t c0 = tsc_start();
  while (std::chrono::steady_clock::now() - w0 < window) {
  }
  const uint64_t c1 = tsc_stop();
  const auto w1 = std::chrono::steady_clock::now();
  const double ns = std::chrono::duration<double, std::nano>(w1 - w0).count();
  return static_cast<double>(c1 - c0) / ns;
}

// Median of several calibrations. One window occasionally reads several percent off (seen under
// WSL2 right after a long replay); the median of five does not.
inline double calibrate_tsc_ghz_median(
    int windows = 5, std::chrono::milliseconds window = std::chrono::milliseconds(100)) {
  std::vector<double> ghz;
  for (int i = 0; i < windows; ++i) {
    ghz.push_back(calibrate_tsc_ghz(window));
  }
  std::sort(ghz.begin(), ghz.end());
  return ghz[ghz.size() / 2];
}

class LatencyHistogram {
 public:
  static constexpr uint64_t kExactLimit = uint64_t{1} << 16;  // cycles; ~15 us at 4 GHz

  LatencyHistogram() : counts_(kExactLimit + 1, 0) {}

  void record(uint64_t cycles) {
    ++counts_[cycles < kExactLimit ? cycles : kExactLimit];
    ++count_;
    sum_ += cycles;
    max_ = std::max(max_, cycles);
    min_ = std::min(min_, cycles);
  }

  void merge(const LatencyHistogram& other) {
    for (std::size_t i = 0; i < counts_.size(); ++i) {
      counts_[i] += other.counts_[i];
    }
    count_ += other.count_;
    sum_ += other.sum_;
    max_ = std::max(max_, other.max_);
    min_ = std::min(min_, other.min_);
  }

  uint64_t count() const { return count_; }
  uint64_t max() const { return max_; }
  uint64_t min() const { return count_ == 0 ? 0 : min_; }
  double mean() const {
    return count_ == 0 ? 0.0 : static_cast<double>(sum_) / static_cast<double>(count_);
  }

  // Smallest cycle value v such that at least a fraction q of samples are <= v. Returns
  // kExactLimit when that value lies in the overflow bucket (read it as "at least").
  uint64_t quantile(double q) const {
    if (count_ == 0) {
      return 0;
    }
    const double target = q * static_cast<double>(count_);
    uint64_t cumulative = 0;
    for (std::size_t v = 0; v < counts_.size(); ++v) {
      cumulative += counts_[v];
      if (static_cast<double>(cumulative) >= target) {
        return v;
      }
    }
    return kExactLimit;
  }

 private:
  std::vector<uint64_t> counts_;  // counts_[v] = samples of exactly v cycles; last = overflow
  uint64_t count_ = 0;
  uint64_t sum_ = 0;
  uint64_t max_ = 0;
  uint64_t min_ = UINT64_MAX;
};

// Cost of the timing itself: an empty tsc_start()/tsc_stop() pair, recorded the same way.
inline LatencyHistogram measure_tsc_overhead(std::size_t samples = 1'000'000) {
  LatencyHistogram h;
  for (std::size_t i = 0; i < samples; ++i) {
    const uint64_t t0 = tsc_start();
    const uint64_t t1 = tsc_stop();
    h.record(t1 - t0);
  }
  return h;
}

}  // namespace itchbook
