#include <gtest/gtest.h>

#include <array>
#include <cstdint>

#include "itchbook/baseline_book.hpp"
#include "itchbook/fast_book.hpp"

using itchbook::BaselineBook;
using itchbook::BookStats;
using itchbook::Event;
using itchbook::EventType;
using itchbook::FastBook;
using itchbook::Level;
using itchbook::Side;

namespace {

constexpr uint16_t kLoc = 7;

Event add(uint64_t ref, Side side, uint32_t price, uint32_t qty, uint16_t locate = kLoc) {
  Event e{};
  e.type = EventType::Add;
  e.order_ref = ref;
  e.side = side;
  e.price = price;
  e.qty = qty;
  e.locate = locate;
  return e;
}

Event reduce(EventType type, uint64_t ref, uint32_t qty, uint16_t locate = kLoc) {
  Event e{};
  e.type = type;
  e.order_ref = ref;
  e.qty = qty;
  e.locate = locate;
  return e;
}

Event del(uint64_t ref, uint16_t locate = kLoc) {
  Event e{};
  e.type = EventType::Delete;
  e.order_ref = ref;
  e.locate = locate;
  return e;
}

Event replace(uint64_t old_ref, uint64_t new_ref, uint32_t price, uint32_t qty,
              uint16_t locate = kLoc) {
  Event e{};
  e.type = EventType::Replace;
  e.order_ref = old_ref;
  e.new_ref = new_ref;
  e.price = price;
  e.qty = qty;
  e.locate = locate;
  return e;
}

template <typename Book>
std::size_t top(const Book& book, Side side, std::array<Level, 5>& out, uint16_t locate = kLoc) {
  return book.top_levels(locate, side, out.data(), out.size());
}

template <typename Book>
Book make_book() {
  return Book();
}
template <>
FastBook make_book<FastBook>() {
  return FastBook(1024);  // small table: the default is sized for a full trading day
}

}  // namespace

// Every behavioural test below runs once per book implementation.
template <typename Book>
class book_behaviour : public ::testing::Test {};
using BookTypes = ::testing::Types<BaselineBook, FastBook>;
TYPED_TEST_SUITE(book_behaviour, BookTypes);

TYPED_TEST(book_behaviour, EmptyBookHasNoLevels) {
  TypeParam book = make_book<TypeParam>();
  std::array<Level, 5> out;
  EXPECT_EQ(top(book, Side::Buy, out), 0u);
  EXPECT_EQ(top(book, Side::Sell, out), 0u);
  EXPECT_TRUE(book.check_invariants());
}

TYPED_TEST(book_behaviour, AddCreatesALevel) {
  TypeParam book = make_book<TypeParam>();
  book.apply(add(1, Side::Buy, 1000, 100));

  std::array<Level, 5> out;
  ASSERT_EQ(top(book, Side::Buy, out), 1u);
  EXPECT_EQ(out[0], (Level{1000, 100, 1}));
  EXPECT_EQ(top(book, Side::Sell, out), 0u);
  EXPECT_EQ(book.order_count(), 1u);
}

TYPED_TEST(book_behaviour, OrdersAtTheSamePriceAggregate) {
  TypeParam book = make_book<TypeParam>();
  book.apply(add(1, Side::Buy, 1000, 100));
  book.apply(add(2, Side::Buy, 1000, 250));

  std::array<Level, 5> out;
  ASSERT_EQ(top(book, Side::Buy, out), 1u);
  EXPECT_EQ(out[0], (Level{1000, 350, 2}));
}

TYPED_TEST(book_behaviour, BidsAreOrderedHighToLowAndAsksLowToHigh) {
  TypeParam book = make_book<TypeParam>();
  book.apply(add(1, Side::Buy, 1000, 10));
  book.apply(add(2, Side::Buy, 1010, 20));
  book.apply(add(3, Side::Buy, 990, 30));
  book.apply(add(4, Side::Sell, 1030, 40));
  book.apply(add(5, Side::Sell, 1020, 50));
  book.apply(add(6, Side::Sell, 1040, 60));

  std::array<Level, 5> out;
  ASSERT_EQ(top(book, Side::Buy, out), 3u);
  EXPECT_EQ(out[0].price, 1010u);
  EXPECT_EQ(out[1].price, 1000u);
  EXPECT_EQ(out[2].price, 990u);
  ASSERT_EQ(top(book, Side::Sell, out), 3u);
  EXPECT_EQ(out[0].price, 1020u);
  EXPECT_EQ(out[1].price, 1030u);
  EXPECT_EQ(out[2].price, 1040u);
}

TYPED_TEST(book_behaviour, TopLevelsStopsAtN) {
  TypeParam book = make_book<TypeParam>();
  for (uint32_t i = 0; i < 8; ++i) {
    book.apply(add(i + 1, Side::Sell, 1000 + i, 10));
  }
  std::array<Level, 5> out;
  ASSERT_EQ(top(book, Side::Sell, out), 5u);
  EXPECT_EQ(out[4].price, 1004u);
}

TYPED_TEST(book_behaviour, PartialExecuteReducesTheLevel) {
  TypeParam book = make_book<TypeParam>();
  book.apply(add(1, Side::Buy, 1000, 100));
  book.apply(reduce(EventType::Execute, 1, 30));

  std::array<Level, 5> out;
  ASSERT_EQ(top(book, Side::Buy, out), 1u);
  EXPECT_EQ(out[0], (Level{1000, 70, 1}));
  EXPECT_EQ(book.order_count(), 1u);
}

TYPED_TEST(book_behaviour, FullExecuteRemovesTheOrderAndTheLevel) {
  TypeParam book = make_book<TypeParam>();
  book.apply(add(1, Side::Buy, 1000, 100));
  book.apply(reduce(EventType::Execute, 1, 100));

  std::array<Level, 5> out;
  EXPECT_EQ(top(book, Side::Buy, out), 0u);
  EXPECT_EQ(book.order_count(), 0u);
  EXPECT_TRUE(book.check_invariants());
}

TYPED_TEST(book_behaviour, ExecutesAddUpAcrossMessages) {
  // "Modify messages are cumulative": two executes of 60 take a 100-share order past zero.
  TypeParam book = make_book<TypeParam>();
  book.apply(add(1, Side::Buy, 1000, 100));
  book.apply(reduce(EventType::Execute, 1, 60));
  book.apply(reduce(EventType::Execute, 1, 40));
  EXPECT_EQ(book.order_count(), 0u);
  EXPECT_EQ(book.stats(), BookStats{});
}

TYPED_TEST(book_behaviour, PartialCancelReducesTheLevel) {
  TypeParam book = make_book<TypeParam>();
  book.apply(add(1, Side::Sell, 1000, 100));
  book.apply(add(2, Side::Sell, 1000, 50));
  book.apply(reduce(EventType::Cancel, 1, 40));

  std::array<Level, 5> out;
  ASSERT_EQ(top(book, Side::Sell, out), 1u);
  EXPECT_EQ(out[0], (Level{1000, 110, 2}));
}

TYPED_TEST(book_behaviour, DeleteRemovesTheRemainingShares) {
  TypeParam book = make_book<TypeParam>();
  book.apply(add(1, Side::Buy, 1000, 100));
  book.apply(add(2, Side::Buy, 1000, 50));
  book.apply(reduce(EventType::Execute, 1, 30));
  book.apply(del(1));

  std::array<Level, 5> out;
  ASSERT_EQ(top(book, Side::Buy, out), 1u);
  EXPECT_EQ(out[0], (Level{1000, 50, 1}));
  EXPECT_EQ(book.order_count(), 1u);
}

TYPED_TEST(book_behaviour, DeletingTheLastOrderRemovesTheLevel) {
  TypeParam book = make_book<TypeParam>();
  book.apply(add(1, Side::Buy, 1000, 100));
  book.apply(del(1));
  std::array<Level, 5> out;
  EXPECT_EQ(top(book, Side::Buy, out), 0u);
  EXPECT_TRUE(book.check_invariants());
}

TYPED_TEST(book_behaviour, ReplaceMovesTheOrderAndKeepsItsSide) {
  TypeParam book = make_book<TypeParam>();
  book.apply(add(1, Side::Sell, 1000, 100));
  book.apply(replace(1, 2, 1010, 80));

  std::array<Level, 5> out;
  ASSERT_EQ(top(book, Side::Sell, out), 1u);
  EXPECT_EQ(out[0], (Level{1010, 80, 1}));
  EXPECT_EQ(top(book, Side::Buy, out), 0u);

  // The old reference is gone; the new one is live.
  book.apply(del(1));
  EXPECT_EQ(book.stats().unknown_ref, 1u);
  book.apply(del(2));
  EXPECT_EQ(top(book, Side::Sell, out), 0u);
  EXPECT_TRUE(book.check_invariants());
}

TYPED_TEST(book_behaviour, SymbolsAreIndependent) {
  TypeParam book = make_book<TypeParam>();
  book.apply(add(1, Side::Buy, 1000, 100, 1));
  book.apply(add(2, Side::Buy, 2000, 200, 2));

  std::array<Level, 5> out;
  ASSERT_EQ(top(book, Side::Buy, out, 1), 1u);
  EXPECT_EQ(out[0].price, 1000u);
  ASSERT_EQ(top(book, Side::Buy, out, 2), 1u);
  EXPECT_EQ(out[0].price, 2000u);
}

TYPED_TEST(book_behaviour, AnomaliesAreCountedNotApplied) {
  TypeParam book = make_book<TypeParam>();
  book.apply(reduce(EventType::Execute, 99, 10));  // unknown ref
  book.apply(del(99));                             // unknown ref
  book.apply(replace(99, 100, 1000, 10));          // unknown ref
  book.apply(add(1, Side::Buy, 1000, 100));
  book.apply(add(1, Side::Buy, 2000, 5));         // duplicate ref
  book.apply(add(2, Side::Buy, 1000, 0));         // zero quantity
  book.apply(reduce(EventType::Cancel, 1, 500));  // more than the order has
  book.apply(Event{});                            // type Invalid

  const BookStats& s = book.stats();
  EXPECT_EQ(s.unknown_ref, 3u);
  EXPECT_EQ(s.duplicate_ref, 1u);
  EXPECT_EQ(s.bad_add, 1u);
  EXPECT_EQ(s.over_reduce, 1u);
  EXPECT_EQ(s.invalid_event, 1u);
  EXPECT_EQ(book.order_count(), 0u);  // the over-sized cancel removed order 1
  EXPECT_TRUE(book.check_invariants());
}

TYPED_TEST(book_behaviour, InvariantsHoldAfterAMixedSequence) {
  TypeParam book = make_book<TypeParam>();
  uint64_t ref = 1;
  for (uint32_t i = 0; i < 200; ++i) {
    book.apply(add(ref++, i % 2 ? Side::Buy : Side::Sell, 1000 + i % 7, 10 + i % 13,
                   static_cast<uint16_t>(i % 5 + 1)));
  }
  for (uint64_t r = 1; r <= 200; r += 3) {
    book.apply(reduce(EventType::Execute, r, 4));
  }
  for (uint64_t r = 2; r <= 200; r += 5) {
    book.apply(replace(r, 1000 + r, 1003 + r % 4, 25));
  }
  for (uint64_t r = 3; r <= 200; r += 4) {
    book.apply(del(r));
  }
  EXPECT_TRUE(book.check_invariants());
}
