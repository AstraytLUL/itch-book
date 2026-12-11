// Probes for FastBook's price-level operations.
//
// FastBook calls probe.on_level_op(op, d) every time it touches a price level, where d is the
// number of levels on that side that are better than the one touched. d is also how many levels
// the scan from the back passes over, and how many elements an insert or erase has to move.
//
//  * NoLevelProbe does nothing and compiles away; it is what FastBook uses.
//  * DepthHistogram records the distribution of d per operation, for tools/analysis.
//
// Design: docs/DESIGN.md, section "Order book design"; results in PERF_LOG.md.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace itchbook {

enum class LevelOp : uint8_t {
  AddExisting,    // add to a level that already exists (scan only)
  AddNew,         // add that creates a level (scan + insert, moves d elements)
  ReduceKept,     // execute/cancel/delete/replace that leaves the level in place (scan only)
  ReduceRemoved,  // ... that empties the level (scan + erase, moves d elements)
};
inline constexpr std::size_t kLevelOpCount = 4;

struct NoLevelProbe {
  void on_level_op(LevelOp, std::size_t) {}
};

// Exact counts for d below kExactLimit, plus an overflow bucket and the true maximum.
class DepthHistogram {
 public:
  static constexpr std::size_t kExactLimit = 4096;

  struct Summary {
    uint64_t count = 0;
    double mean = 0;
    uint64_t p50 = 0, p90 = 0, p99 = 0, p999 = 0, p9999 = 0;  // kExactLimit means "at least that"
    uint64_t max = 0;
  };

  void on_level_op(LevelOp op, std::size_t d) {
    const std::size_t k = static_cast<std::size_t>(op);
    ++counts_[k][d < kExactLimit ? d : kExactLimit];
    sums_[k] += d;
    if (d > max_[k]) {
      max_[k] = d;
    }
  }

  // Number of operations of kind `op` with lo <= d < hi.
  uint64_t count_between(LevelOp op, std::size_t lo, std::size_t hi) const {
    return range(counts_[static_cast<std::size_t>(op)], lo, hi);
  }
  uint64_t count_between_all(std::size_t lo, std::size_t hi) const {
    uint64_t n = 0;
    for (const auto& c : counts_) {
      n += range(c, lo, hi);
    }
    return n;
  }

  Summary summary(LevelOp op) const {
    const std::size_t k = static_cast<std::size_t>(op);
    return summarize(counts_[k], sums_[k], max_[k]);
  }
  Summary summary_all() const {
    Buckets all{};
    uint64_t sum = 0;
    uint64_t max = 0;
    for (std::size_t k = 0; k < kLevelOpCount; ++k) {
      for (std::size_t d = 0; d <= kExactLimit; ++d) {
        all[d] += counts_[k][d];
      }
      sum += sums_[k];
      max = max_[k] > max ? max_[k] : max;
    }
    return summarize(all, sum, max);
  }

 private:
  using Buckets = std::array<uint64_t, kExactLimit + 1>;  // last entry: d >= kExactLimit

  static uint64_t range(const Buckets& c, std::size_t lo, std::size_t hi) {
    uint64_t n = 0;
    for (std::size_t d = lo; d < hi && d <= kExactLimit; ++d) {
      n += c[d];
    }
    return n;
  }

  // The q-quantile is the smallest d such that at least a fraction q of operations have depth <= d.
  static uint64_t quantile(const Buckets& c, uint64_t n, double q) {
    const double target = q * static_cast<double>(n);
    uint64_t cumulative = 0;
    for (std::size_t d = 0; d <= kExactLimit; ++d) {
      cumulative += c[d];
      if (static_cast<double>(cumulative) >= target) {
        return d;
      }
    }
    return kExactLimit;
  }

  static Summary summarize(const Buckets& c, uint64_t sum, uint64_t max) {
    Summary s;
    for (uint64_t v : c) {
      s.count += v;
    }
    if (s.count == 0) {
      return s;
    }
    s.mean = static_cast<double>(sum) / static_cast<double>(s.count);
    s.p50 = quantile(c, s.count, 0.50);
    s.p90 = quantile(c, s.count, 0.90);
    s.p99 = quantile(c, s.count, 0.99);
    s.p999 = quantile(c, s.count, 0.999);
    s.p9999 = quantile(c, s.count, 0.9999);
    s.max = max;
    return s;
  }

  std::array<Buckets, kLevelOpCount> counts_{};
  std::array<uint64_t, kLevelOpCount> sums_{};
  std::array<uint64_t, kLevelOpCount> max_{};
};

}  // namespace itchbook
