#include <gtest/gtest.h>

#include <cstdint>
#include <random>
#include <unordered_map>

#include "itchbook/flat_hash.hpp"

using itchbook::FlatOrderTable;
using itchbook::OrderEntry;
using itchbook::Side;

namespace {

OrderEntry entry(uint64_t ref, uint32_t price = 1, uint32_t qty = 1) {
  return OrderEntry{ref, price, qty, 3, Side::Sell};
}

}  // namespace

TEST(flat_hash, StartsEmpty) {
  FlatOrderTable t(16);
  EXPECT_EQ(t.size(), 0u);
  EXPECT_EQ(t.find(1), nullptr);
  EXPECT_FALSE(t.erase(1));
}

TEST(flat_hash, InsertFindErase) {
  FlatOrderTable t(16);
  ASSERT_TRUE(t.insert(entry(42, 1000, 77)));
  const OrderEntry* e = t.find(42);
  ASSERT_NE(e, nullptr);
  EXPECT_EQ(e->price, 1000u);
  EXPECT_EQ(e->qty, 77u);
  EXPECT_EQ(e->locate, 3u);
  EXPECT_EQ(e->side, Side::Sell);
  EXPECT_EQ(t.size(), 1u);

  EXPECT_TRUE(t.erase(42));
  EXPECT_EQ(t.find(42), nullptr);
  EXPECT_EQ(t.size(), 0u);
  EXPECT_FALSE(t.erase(42));
}

TEST(flat_hash, DuplicateInsertIsRejectedAndKeepsTheOriginal) {
  FlatOrderTable t(16);
  ASSERT_TRUE(t.insert(entry(5, 100, 1)));
  EXPECT_FALSE(t.insert(entry(5, 999, 2)));
  EXPECT_EQ(t.size(), 1u);
  EXPECT_EQ(t.find(5)->price, 100u);
}

TEST(flat_hash, ReferenceZeroIsAValidKey) {
  FlatOrderTable t(16);
  ASSERT_TRUE(t.insert(entry(0, 11, 22)));
  ASSERT_NE(t.find(0), nullptr);
  EXPECT_EQ(t.find(0)->qty, 22u);
}

TEST(flat_hash, EntriesAreModifiableInPlace) {
  FlatOrderTable t(16);
  t.insert(entry(9, 100, 50));
  t.find(9)->qty = 20;
  EXPECT_EQ(t.find(9)->qty, 20u);
}

TEST(flat_hash, GrowsAndCountsRehashes) {
  FlatOrderTable t(16);
  EXPECT_EQ(t.capacity(), 16u);
  for (uint64_t i = 0; i < 100; ++i) {
    ASSERT_TRUE(t.insert(entry(i, static_cast<uint32_t>(i))));
  }
  EXPECT_EQ(t.size(), 100u);
  EXPECT_GT(t.rehashes(), 0u);
  EXPECT_GE(t.capacity(), 200u);  // load factor stays at or under 50%
  for (uint64_t i = 0; i < 100; ++i) {
    ASSERT_NE(t.find(i), nullptr) << i;
    EXPECT_EQ(t.find(i)->price, i);
  }
}

TEST(flat_hash, NoRehashWhenPreSized) {
  FlatOrderTable t(1024);
  for (uint64_t i = 0; i < 512; ++i) {
    t.insert(entry(i));
  }
  EXPECT_EQ(t.rehashes(), 0u);
}

TEST(flat_hash, RandomOperationsMatchUnorderedMap) {
  // Small table + small key range forces long probe clusters, wraparound at the end of the
  // array, and many backward-shift deletions. Any lost entry shows up as a mismatch.
  std::mt19937_64 rng(12345);
  FlatOrderTable table(16);
  std::unordered_map<uint64_t, uint32_t> reference;

  for (int step = 0; step < 200000; ++step) {
    const uint64_t ref = rng() % 300;
    const int op = static_cast<int>(rng() % 3);
    if (op == 0) {
      const uint32_t value = static_cast<uint32_t>(rng());
      const bool inserted = table.insert(entry(ref, value));
      EXPECT_EQ(inserted, reference.emplace(ref, value).second);
    } else if (op == 1) {
      EXPECT_EQ(table.erase(ref), reference.erase(ref) == 1);
    } else {
      const OrderEntry* e = table.find(ref);
      const auto it = reference.find(ref);
      ASSERT_EQ(e != nullptr, it != reference.end()) << "step " << step;
      if (e != nullptr) {
        EXPECT_EQ(e->price, it->second);
      }
    }
    ASSERT_EQ(table.size(), reference.size());
  }

  std::size_t visited = 0;
  table.for_each([&](const OrderEntry& e) {
    ++visited;
    EXPECT_EQ(reference.at(e.ref), e.price);
  });
  EXPECT_EQ(visited, reference.size());
}
