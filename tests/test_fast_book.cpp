// FastBook-specific behaviour: level ordering under out-of-order inserts, and the counters that
// back the "no allocation on the hot path" claim. Behaviour shared with BaselineBook is in
// test_books.cpp.
#include <gtest/gtest.h>

#include <array>
#include <cstdint>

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
