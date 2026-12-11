#include <gtest/gtest.h>

#include <cstdint>

#include "itchbook/histogram.hpp"

using itchbook::LatencyHistogram;

TEST(histogram, EmptyHistogram) {
  LatencyHistogram h;
  EXPECT_EQ(h.count(), 0u);
  EXPECT_EQ(h.quantile(0.5), 0u);
  EXPECT_EQ(h.min(), 0u);
  EXPECT_EQ(h.max(), 0u);
  EXPECT_EQ(h.mean(), 0.0);
}

TEST(histogram, QuantilesOfAKnownDistribution) {
  LatencyHistogram h;
  for (uint64_t v = 1; v <= 1000; ++v) {  // 1..1000 cycles, once each
    h.record(v);
  }
  EXPECT_EQ(h.count(), 1000u);
  EXPECT_EQ(h.quantile(0.50), 500u);
  EXPECT_EQ(h.quantile(0.90), 900u);
  EXPECT_EQ(h.quantile(0.99), 990u);
  EXPECT_EQ(h.quantile(0.999), 999u);
  EXPECT_EQ(h.quantile(1.0), 1000u);
  EXPECT_EQ(h.min(), 1u);
  EXPECT_EQ(h.max(), 1000u);
  EXPECT_DOUBLE_EQ(h.mean(), 500.5);
}

TEST(histogram, OverflowKeepsTheTrueMaximum) {
  LatencyHistogram h;
  for (int i = 0; i < 99; ++i) {
    h.record(10);
  }
  h.record(5'000'000);  // far beyond the exact range
  EXPECT_EQ(h.quantile(0.99), 10u);
  EXPECT_EQ(h.quantile(1.0), LatencyHistogram::kExactLimit);  // "at least the limit"
  EXPECT_EQ(h.max(), 5'000'000u);
}

TEST(histogram, MergeAddsCounts) {
  LatencyHistogram a;
  LatencyHistogram b;
  a.record(5);
  a.record(7);
  b.record(3);
  b.record(100);
  a.merge(b);
  EXPECT_EQ(a.count(), 4u);
  EXPECT_EQ(a.min(), 3u);
  EXPECT_EQ(a.max(), 100u);
  EXPECT_EQ(a.quantile(0.5), 5u);
}

TEST(tsc, TimestampsMoveForwardAndCalibrationIsPlausible) {
  const uint64_t t0 = itchbook::tsc_start();
  const uint64_t t1 = itchbook::tsc_stop();
  EXPECT_GE(t1, t0);
  const double ghz = itchbook::calibrate_tsc_ghz(std::chrono::milliseconds(50));
  EXPECT_GT(ghz, 0.5);  // any x86 TSC of the last 15 years ticks between 0.5 and 10 GHz
  EXPECT_LT(ghz, 10.0);
}

TEST(tsc, OverheadIsSmall) {
  const LatencyHistogram h = itchbook::measure_tsc_overhead(10'000);
  EXPECT_EQ(h.count(), 10'000u);
  EXPECT_LT(h.quantile(0.5), 1000u);  // tens of cycles in practice; generous bound for CI
}
