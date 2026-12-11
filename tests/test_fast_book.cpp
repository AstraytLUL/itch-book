// FastBook-specific behaviour: level ordering under out-of-order inserts, and the counters that
// back the "no allocation on the hot path" claim. Behaviour shared with BaselineBook is in
// test_books.cpp.
#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <type_traits>

#include "itchbook/fast_book.hpp"

using itchbook::Event;
using itchbook::EventType;
using itchbook::FastBook;
using itchbook::Level;
using itchbook::Side;

namespace {

Event add(uint64_t ref, Side side, uint32_t price, uint32_t qty, uint16_t locate = 1) {
  Event e{};
  e.type = EventType::Add;
  e.order_ref = ref;
  e.side = side;
  e.price = price;
  e.qty = qty;
  e.locate = locate;
  return e;
}

Event del(uint64_t ref) {
  Event e{};
  e.type = EventType::Delete;
  e.order_ref = ref;
  return e;
}

}  // namespace

TEST(fast_book, LevelsStaySortedWhenInsertedInAnyOrder) {
  FastBook book(1024);
  // Prices arrive shuffled, for both sides: the vector must still end up sorted.
  const uint32_t prices[] = {1005, 1001, 1009, 1003, 1007, 1002, 1008};
  uint64_t ref = 1;
  for (uint32_t p : prices) {
    book.apply(add(ref++, Side::Buy, p, 10));
    book.apply(add(ref++, Side::Sell, p + 100, 10));
  }
  std::array<Level, 16> out;
  ASSERT_EQ(book.top_levels(1, Side::Buy, out.data(), out.size()), 7u);
  for (std::size_t i = 1; i < 7; ++i) {
    EXPECT_GT(out[i - 1].price, out[i].price);  // best (highest) bid first
  }
  EXPECT_EQ(out[0].price, 1009u);
  ASSERT_EQ(book.top_levels(1, Side::Sell, out.data(), out.size()), 7u);
  for (std::size_t i = 1; i < 7; ++i) {
    EXPECT_LT(out[i - 1].price, out[i].price);  // best (lowest) ask first
  }
  EXPECT_EQ(out[0].price, 1101u);
  EXPECT_TRUE(book.check_invariants());
}

TEST(fast_book, RemovingAMiddleLevelKeepsTheRestInOrder) {
  FastBook book(1024);
  book.apply(add(1, Side::Buy, 1000, 10));
  book.apply(add(2, Side::Buy, 1001, 10));
  book.apply(add(3, Side::Buy, 1002, 10));
  book.apply(del(2));

  std::array<Level, 4> out;
  ASSERT_EQ(book.top_levels(1, Side::Buy, out.data(), out.size()), 2u);
  EXPECT_EQ(out[0].price, 1002u);
  EXPECT_EQ(out[1].price, 1000u);
  EXPECT_TRUE(book.check_invariants());
}

TEST(fast_book, PriceZeroAndMaxPriceAreHandledOnBothSides) {
  // Asks are stored under the complement of the price, which must not overflow at the extremes.
  FastBook book(1024);
  book.apply(add(1, Side::Sell, 0, 5));
  book.apply(add(2, Side::Sell, UINT32_MAX, 5));
  book.apply(add(3, Side::Buy, 0, 5));
  book.apply(add(4, Side::Buy, UINT32_MAX, 5));

  std::array<Level, 4> out;
  ASSERT_EQ(book.top_levels(1, Side::Sell, out.data(), out.size()), 2u);
  EXPECT_EQ(out[0].price, 0u);
  EXPECT_EQ(out[1].price, UINT32_MAX);
  ASSERT_EQ(book.top_levels(1, Side::Buy, out.data(), out.size()), 2u);
  EXPECT_EQ(out[0].price, UINT32_MAX);
  EXPECT_EQ(out[1].price, 0u);
}

TEST(fast_book, PreparedSymbolDoesNotAllocateWithinItsReservation) {
  FastBook book(1024);
  book.prepare_symbol(1);
  for (uint32_t i = 0; i < 50; ++i) {  // 50 distinct levels on each side, under the 64 reserved
    book.apply(add(2 * i + 1, Side::Buy, 1000 + i, 10));
    book.apply(add(2 * i + 2, Side::Sell, 2000 + i, 10));
  }
  EXPECT_EQ(book.level_growths(), 0u);
  EXPECT_EQ(book.table_rehashes(), 0u);
}

TEST(fast_book, UnpreparedSymbolAndOverflowAreCounted) {
  FastBook book(1024);
  book.apply(add(1, Side::Buy, 1000, 10));  // locate 1 was never prepared
  EXPECT_GT(book.level_growths(), 0u);

  FastBook small(16);  // table of 32 slots: the 17th open order exceeds 50% load and grows it
  for (uint64_t i = 1; i <= 40; ++i) {
    small.apply(add(i, Side::Buy, 1000, 1));
  }
  EXPECT_GT(small.table_rehashes(), 0u);
  EXPECT_EQ(small.order_count(), 40u);
  EXPECT_TRUE(small.check_invariants());
}

// ---------------------------------------------------------------------------
// Level-depth probe (level_probe.hpp): records d = number of better levels per operation.
// ---------------------------------------------------------------------------

using itchbook::BasicFastBook;
using itchbook::DepthHistogram;
using itchbook::LevelOp;

TEST(level_probe, RecordsTheNumberOfBetterLevels) {
  BasicFastBook<DepthHistogram> book(1024);
  book.apply(add(1, Side::Buy, 1000, 10));  // new level, nothing better: d = 0
  book.apply(add(2, Side::Buy, 1010, 10));  // new best level: d = 0
  book.apply(add(3, Side::Buy, 1005, 10));  // new level below 1010: d = 1
  book.apply(add(4, Side::Buy, 1000, 10));  // existing level below 1010 and 1005: d = 2
  book.apply(del(4));                       // level 1000 keeps order 1: d = 2
  book.apply(del(2));                       // removes the best level: d = 0

  const DepthHistogram& h = book.probe();
  EXPECT_EQ(h.count_between(LevelOp::AddNew, 0, 1), 2u);
  EXPECT_EQ(h.count_between(LevelOp::AddNew, 1, 2), 1u);
  EXPECT_EQ(h.count_between(LevelOp::AddExisting, 2, 3), 1u);
  EXPECT_EQ(h.count_between(LevelOp::ReduceKept, 2, 3), 1u);
  EXPECT_EQ(h.count_between(LevelOp::ReduceRemoved, 0, 1), 1u);
  EXPECT_EQ(h.summary_all().count, 6u);
  EXPECT_EQ(h.summary_all().max, 2u);
}

TEST(level_probe, AsksCountBetterLevelsTheSameWay) {
  // For asks "better" means lower: a new ask above two existing ones has d = 2.
  BasicFastBook<DepthHistogram> book(1024);
  book.apply(add(1, Side::Sell, 1000, 10));
  book.apply(add(2, Side::Sell, 1001, 10));
  book.apply(add(3, Side::Sell, 1002, 10));
  EXPECT_EQ(book.probe().count_between(LevelOp::AddNew, 2, 3), 1u);
}

TEST(level_probe, QuantilesOfAKnownDistribution) {
  DepthHistogram h;
  for (std::size_t d = 0; d < 100; ++d) {  // d = 0..99, once each
    h.on_level_op(LevelOp::AddExisting, d);
  }
  h.on_level_op(LevelOp::AddExisting, 10'000);  // beyond the exact range: overflow bucket
  const DepthHistogram::Summary s = h.summary(LevelOp::AddExisting);
  EXPECT_EQ(s.count, 101u);
  EXPECT_EQ(s.p50, 50u);  // 51 of 101 values are <= 50, the first to reach half
  EXPECT_EQ(s.p90, 90u);
  EXPECT_EQ(s.p99, 99u);
  EXPECT_EQ(s.p999, DepthHistogram::kExactLimit);  // reported as "at least the limit"
  EXPECT_EQ(s.max, 10'000u);
  EXPECT_NEAR(s.mean, (4950.0 + 10000.0) / 101.0, 1e-9);
}

TEST(level_probe, ProbeDoesNotChangeBookResults) {
  BasicFastBook<DepthHistogram> probed(1024);
  FastBook plain(1024);
  for (uint64_t i = 1; i <= 300; ++i) {
    const Event e = add(i, i % 2 ? Side::Buy : Side::Sell, static_cast<uint32_t>(900 + i % 37), 5);
    probed.apply(e);
    plain.apply(e);
  }
  for (uint64_t i = 1; i <= 300; i += 4) {
    probed.apply(del(i));
    plain.apply(del(i));
  }
  std::array<Level, 64> a;
  std::array<Level, 64> b;
  for (Side side : {Side::Buy, Side::Sell}) {
    const std::size_t na = probed.top_levels(1, side, a.data(), a.size());
    ASSERT_EQ(na, plain.top_levels(1, side, b.data(), b.size()));
    for (std::size_t i = 0; i < na; ++i) {
      EXPECT_EQ(a[i], b[i]);
    }
  }
  // The default probe is an empty type stored with [[no_unique_address]], so FastBook pays nothing
  // for it: same size as a book whose probe is a different empty type.
  static_assert(std::is_empty_v<itchbook::NoLevelProbe>);
  struct OtherEmptyProbe {
    void on_level_op(LevelOp, std::size_t) {}
  };
  static_assert(sizeof(FastBook) == sizeof(BasicFastBook<OtherEmptyProbe>));
}
