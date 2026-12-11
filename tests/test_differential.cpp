// Differential tests: BaselineBook is simple enough to trust by reading, so FastBook must match
// it exactly. Two variants:
//  * a randomized event stream (always runs), and
//  * a real ITCH file, enabled by setting ITCHBOOK_SAMPLE to its path. ITCHBOOK_SAMPLE_MB limits
//    how much of the file is replayed (default 500 MiB; 0 means the whole file).
// On any mismatch the message index is printed, so the failure can be replayed.
#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <random>
#include <vector>

#include "itchbook/baseline_book.hpp"
#include "itchbook/fast_book.hpp"
#include "itchbook/mapped_file.hpp"
#include "itchbook/parser.hpp"

using itchbook::BaselineBook;
using itchbook::Event;
using itchbook::EventType;
using itchbook::FastBook;
using itchbook::Level;
using itchbook::Side;

namespace {

constexpr std::size_t kDepth = 5;

// Returns true if both books show the same top levels for this symbol, on both sides.
bool same_top(const BaselineBook& a, const FastBook& b, uint16_t locate, Side side) {
  std::array<Level, kDepth> la{};
  std::array<Level, kDepth> lb{};
  const std::size_t na = a.top_levels(locate, side, la.data(), kDepth);
  const std::size_t nb = b.top_levels(locate, side, lb.data(), kDepth);
  if (na != nb) {
    return false;
  }
  for (std::size_t i = 0; i < na; ++i) {
    if (!(la[i] == lb[i])) {
      return false;
    }
  }
  return true;
}

// Applies each event to both books and checks the touched symbol straight away.
struct DiffHandler {
  BaselineBook& baseline;
  FastBook& fast;
  bool failed = false;
  uint32_t first_bad_index = 0;
  uint16_t first_bad_locate = 0;

  void on_event(const Event& e) {
    baseline.apply(e);
    fast.apply(e);
    if (!failed && !(same_top(baseline, fast, e.locate, Side::Buy) &&
                     same_top(baseline, fast, e.locate, Side::Sell))) {
      failed = true;
      first_bad_index = e.index;
      first_bad_locate = e.locate;
    }
  }
  void on_stock(uint16_t locate, const uint8_t*) {
    Event e{};
    e.type = EventType::Symbol;
    e.locate = locate;
    baseline.apply(e);
    fast.apply(e);
  }
};

void expect_books_match_everywhere(const BaselineBook& baseline, const FastBook& fast) {
  for (std::size_t locate = 0; locate < 65536; ++locate) {
    for (Side side : {Side::Buy, Side::Sell}) {
      ASSERT_TRUE(same_top(baseline, fast, static_cast<uint16_t>(locate), side))
          << "locate " << locate << (side == Side::Buy ? " bids" : " asks");
    }
  }
  EXPECT_EQ(baseline.order_count(), fast.order_count());
  EXPECT_EQ(baseline.stats(), fast.stats());
  EXPECT_TRUE(baseline.check_invariants());
  EXPECT_TRUE(fast.check_invariants());
}

}  // namespace

TEST(Differential, RandomStreamMatches) {
  std::mt19937_64 rng(2019);
  BaselineBook baseline;
  FastBook fast(1 << 14);
  DiffHandler handler{baseline, fast};

  std::vector<uint64_t> live;  // references we believe are open (some will go stale on purpose)
  uint64_t next_ref = 1;
  constexpr int kEvents = 300000;

  for (int i = 0; i < kEvents; ++i) {
    Event e{};
    e.index = static_cast<uint32_t>(i);
    e.locate = static_cast<uint16_t>(1 + rng() % 12);
    const unsigned roll = static_cast<unsigned>(rng() % 100);

    if (roll < 40 || live.empty()) {
      e.type = EventType::Add;
      e.order_ref = next_ref++;
      e.side = rng() % 2 ? Side::Buy : Side::Sell;
      // Prices cluster tightly (many orders per level) with an occasional far-away outlier.
      e.price = static_cast<uint32_t>(rng() % 20 == 0 ? 500 + rng() % 5000 : 1000 + rng() % 25);
      e.qty = static_cast<uint32_t>(rng() % 700);  // includes 0, which is rejected as bad_add
      live.push_back(e.order_ref);
    } else {
      const std::size_t pick = rng() % live.size();
      e.order_ref = rng() % 50 == 0 ? next_ref + 1000 : live[pick];  // sometimes unknown
      if (roll < 65) {
        e.type = rng() % 2 ? EventType::Execute : EventType::Cancel;
        e.qty = static_cast<uint32_t>(1 + rng() % 400);  // sometimes more than remains
      } else if (roll < 85) {
        e.type = EventType::Delete;
        live[pick] = live.back();
        live.pop_back();
      } else {
        e.type = EventType::Replace;
        e.new_ref = rng() % 40 == 0 ? e.order_ref : next_ref++;  // sometimes a duplicate ref
        e.price = static_cast<uint32_t>(1000 + rng() % 25);
        e.qty = static_cast<uint32_t>(1 + rng() % 700);
        live[pick] = e.new_ref;
      }
    }
    handler.on_event(e);
    ASSERT_FALSE(handler.failed) << "books diverged at event " << handler.first_bad_index
                                 << " (locate " << handler.first_bad_locate << ")";
  }
  expect_books_match_everywhere(baseline, fast);
  // The stream deliberately includes bad input, so the anomaly counters must have fired.
  EXPECT_GT(baseline.stats().unknown_ref, 0u);
  EXPECT_GT(baseline.stats().over_reduce, 0u);
  EXPECT_GT(baseline.stats().bad_add, 0u);
}

TEST(Differential, BaselineMatchesFast) {
  const char* path = std::getenv("ITCHBOOK_SAMPLE");
  if (path == nullptr) {
    GTEST_SKIP() << "ITCHBOOK_SAMPLE not set";
  }
  std::size_t limit_mb = 500;
  if (const char* mb = std::getenv("ITCHBOOK_SAMPLE_MB")) {
    limit_mb = static_cast<std::size_t>(std::strtoull(mb, nullptr, 10));
  }

  const itchbook::MappedFile file(path);
  std::size_t size = file.size();
  if (limit_mb != 0 && limit_mb * 1024 * 1024 < size) {
    size = limit_mb * 1024 * 1024;
  }

  BaselineBook baseline;
  FastBook fast;
  DiffHandler handler{baseline, fast};
  const itchbook::ParseResult result = itchbook::parse(file.data(), size, handler);

  EXPECT_FALSE(handler.failed) << "books diverged at message " << handler.first_bad_index
                               << " (locate " << handler.first_bad_locate << ")";
  if (limit_mb == 0) {
    EXPECT_EQ(result.status, itchbook::ParseStatus::Ok);
  }
  expect_books_match_everywhere(baseline, fast);
  EXPECT_EQ(fast.table_rehashes(), 0u);
  RecordProperty("messages", static_cast<int>(result.messages));
}
