#include <gtest/gtest.h>

#include <atomic>
#include <cstdint>
#include <random>
#include <thread>
#include <vector>

#include "itchbook/event.hpp"
#include "itchbook/spsc_queue.hpp"

using itchbook::Event;
using itchbook::SpscQueue;

TEST(spsc_queue, StartsEmpty) {
  SpscQueue<uint64_t, 8> q;
  uint64_t v = 0;
  EXPECT_FALSE(q.try_pop(v));
  uint64_t batch[4];
  EXPECT_EQ(q.try_pop_n(batch, 4), 0u);
}

TEST(spsc_queue, PushThenPopKeepsOrder) {
  SpscQueue<uint64_t, 8> q;
  for (uint64_t i = 0; i < 5; ++i) {
    ASSERT_TRUE(q.try_push(i * 10));
  }
  for (uint64_t i = 0; i < 5; ++i) {
    uint64_t v = 99;
    ASSERT_TRUE(q.try_pop(v));
    EXPECT_EQ(v, i * 10);
  }
  uint64_t v = 0;
  EXPECT_FALSE(q.try_pop(v));
}

TEST(spsc_queue, FullQueueRejectsPushUntilAPop) {
  SpscQueue<uint64_t, 4> q;
  for (uint64_t i = 0; i < 4; ++i) {
    ASSERT_TRUE(q.try_push(i));
  }
  EXPECT_FALSE(q.try_push(100));  // exactly Capacity items fit, no slot is sacrificed

  uint64_t v = 0;
  ASSERT_TRUE(q.try_pop(v));
  EXPECT_EQ(v, 0u);
  EXPECT_TRUE(q.try_push(100));
  EXPECT_FALSE(q.try_push(101));
}

TEST(spsc_queue, WrapsAroundManyTimes) {
  SpscQueue<uint64_t, 4> q;
  uint64_t next_in = 0;
  uint64_t next_out = 0;
  for (int round = 0; round < 1000; ++round) {
    for (int i = 0; i < 3; ++i) {
      ASSERT_TRUE(q.try_push(next_in++));
    }
    for (int i = 0; i < 3; ++i) {
      uint64_t v = 0;
      ASSERT_TRUE(q.try_pop(v));
      EXPECT_EQ(v, next_out++);
    }
  }
}

TEST(spsc_queue, PopNTakesWhatIsAvailableAcrossTheWrapPoint) {
  SpscQueue<uint64_t, 8> q;
  uint64_t v = 0;
  for (uint64_t i = 0; i < 6; ++i) {
    q.try_push(i);
  }
  for (int i = 0; i < 6; ++i) {
    q.try_pop(v);  // head is now at 6, so the next batch straddles the end of the array
  }
  for (uint64_t i = 100; i < 107; ++i) {
    ASSERT_TRUE(q.try_push(i));
  }
  uint64_t out[16];
  ASSERT_EQ(q.try_pop_n(out, 16), 7u);
  for (uint64_t i = 0; i < 7; ++i) {
    EXPECT_EQ(out[i], 100 + i);
  }
  EXPECT_EQ(q.try_pop_n(out, 16), 0u);
}

TEST(spsc_queue, PopNRespectsTheCallersLimit) {
  SpscQueue<uint64_t, 8> q;
  for (uint64_t i = 0; i < 8; ++i) {
    q.try_push(i);
  }
  uint64_t out[3];
  EXPECT_EQ(q.try_pop_n(out, 3), 3u);
  EXPECT_EQ(out[2], 2u);
  EXPECT_EQ(q.try_pop_n(out, 3), 3u);
  EXPECT_EQ(out[0], 3u);
}

TEST(spsc_queue, CarriesEvents) {
  SpscQueue<Event, 4> q;
  Event e{};
  e.order_ref = 0xDEADBEEFCAFEull;
  e.price = 1234;
  e.index = 7;
  ASSERT_TRUE(q.try_push(e));
  Event out{};
  ASSERT_TRUE(q.try_pop(out));
  EXPECT_EQ(out.order_ref, e.order_ref);
  EXPECT_EQ(out.price, 1234u);
  EXPECT_EQ(out.index, 7u);
}

// Property test: one producer thread, one consumer thread, a known sequence. Everything pushed
// must arrive, once, in order, with randomized consumer batch sizes. Run under TSan as well.
TEST(spsc_queue, TwoThreadsDeliverEverythingInOrder) {
  constexpr uint64_t kItems = 20'000'000;
  SpscQueue<uint64_t, 1024> q;  // small, so the queue is constantly full or empty at the edges

  std::thread producer([&] {
    for (uint64_t i = 0; i < kItems; ++i) {
      while (!q.try_push(i)) {
        std::this_thread::yield();
      }
    }
  });

  std::mt19937 rng(7);
  uint64_t expected = 0;
  uint64_t batch[64];
  bool in_order = true;
  while (expected < kItems) {
    const std::size_t want = 1 + rng() % 64;
    const std::size_t got = q.try_pop_n(batch, want);
    for (std::size_t i = 0; i < got; ++i) {
      if (batch[i] != expected + i) {
        in_order = false;
      }
    }
    expected += got;
    if (got == 0) {
      std::this_thread::yield();
    }
  }
  producer.join();

  EXPECT_TRUE(in_order);
  EXPECT_EQ(expected, kItems);
  uint64_t v = 0;
  EXPECT_FALSE(q.try_pop(v));
}
