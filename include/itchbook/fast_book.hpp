// FastBook: locate-indexed books, flat order table, sorted-vector aggregated levels.
//
// Layout choices (the speedup over BaselineBook is measured end to end; see PERF_LOG.md):
//  * books are found by array index on the stock locate, with no hashing;
//  * all open orders live in one preallocated open-addressing table (flat_hash.hpp);
//  * each side's price levels are a contiguous sorted std::vector with the BEST level at the
//    back, so the common case (activity near the top of the book) scans a few elements and
//    shifts almost nothing.
//
// Both sides use the same code: a level's sort key is the price for bids and the bitwise
// complement of the price for asks, so "best" is always the largest key, at the back.
//
// The Probe template parameter observes every level operation (see level_probe.hpp). FastBook
// uses NoLevelProbe, whose empty call compiles away; analysis tools plug in DepthHistogram.
//
// Design: docs/DESIGN.md, section "Order book design".
#pragma once
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <map>
#include <tuple>
#include <vector>

#include "itchbook/book_common.hpp"
#include "itchbook/event.hpp"
#include "itchbook/flat_hash.hpp"
#include "itchbook/level_probe.hpp"

namespace itchbook {

template <typename Probe = NoLevelProbe>
class BasicFastBook {
 public:
  static constexpr std::size_t kDefaultLevelsPerSide = 64;

  // `max_open_orders` sizes the order table so it stays under 50% load without growing.
  explicit BasicFastBook(std::size_t max_open_orders = std::size_t{1} << 22,
                         std::size_t levels_per_side = kDefaultLevelsPerSide)
      : orders_(max_open_orders * 2), books_(kLocates), levels_per_side_(levels_per_side) {}

  // Reserves level storage for a symbol. Called while the stock directory is read, so the
  // allocation happens at startup and not on the first order.
  void prepare_symbol(uint16_t locate) {
    for (auto& side : books_[locate].sides) {
      if (side.capacity() < levels_per_side_) {
        side.reserve(levels_per_side_);
      }
    }
  }

  // Forced inline: whether GCC inlines this into the replay loop flips with unrelated edits to
  // the caller (one extra call site cost 20% end to end). The switch is the whole hot path.
  [[gnu::always_inline]] inline void apply(const Event& e) {
    switch (e.type) {
      case EventType::Add:
        add(e.order_ref, e.locate, e.side, e.price, e.qty);
        break;
      case EventType::Execute:
      case EventType::Cancel:
        reduce(e.order_ref, e.qty);
        break;
      case EventType::Delete:
        remove(e.order_ref);
        break;
      case EventType::Replace:
        replace(e.order_ref, e.new_ref, e.price, e.qty);
        break;
      case EventType::Symbol:
        prepare_symbol(e.locate);
        break;
      case EventType::Invalid:
        ++stats_.invalid_event;
        break;
    }
  }

  // Writes up to `n` best levels of one side into `out`, best first, and returns how many.
  std::size_t top_levels(uint16_t locate, Side side, Level* out, std::size_t n) const {
    const std::vector<Lvl>& levels = books_[locate].sides[index(side)];
    std::size_t written = 0;
    for (std::size_t i = levels.size(); i > 0 && written < n; --i) {
      const Lvl& l = levels[i - 1];
      out[written++] = Level{price_of(side, l.key), l.qty, l.orders};
    }
    return written;
  }

  std::size_t order_count() const { return orders_.size(); }
  const BookStats& stats() const { return stats_; }

  // Allocation events after construction, to check the "zero allocation on the hot path" claim:
  // the order table doubling, or a level vector outgrowing its reservation.
  std::size_t table_rehashes() const { return orders_.rehashes(); }
  std::size_t level_growths() const { return level_growths_; }
  // Deepest a single side has ever been; sizes the per-side reservation.
  std::size_t max_levels_seen() const { return max_levels_seen_; }

  const Probe& probe() const { return probe_; }

  // Recomputes every level from the order table and compares: totals must equal the sum of the
  // orders, levels must be strictly sorted, and no level may be empty.
  bool check_invariants() const {
    std::map<std::tuple<uint16_t, std::size_t, uint32_t>, std::pair<uint64_t, uint32_t>> expected;
    orders_.for_each([&](const OrderEntry& o) {
      auto& agg = expected[{o.locate, index(o.side), key_of(o.side, o.price)}];
      agg.first += o.qty;
      ++agg.second;
    });
    std::size_t levels_seen = 0;
    for (std::size_t locate = 0; locate < kLocates; ++locate) {
      for (std::size_t s = 0; s < 2; ++s) {
        const std::vector<Lvl>& levels = books_[locate].sides[s];
        for (std::size_t i = 0; i < levels.size(); ++i) {
          const Lvl& l = levels[i];
          if (l.qty == 0 || l.orders == 0 || (i > 0 && levels[i - 1].key >= l.key)) {
            return false;
          }
          const auto it = expected.find({static_cast<uint16_t>(locate), s, l.key});
          if (it == expected.end() || it->second.first != l.qty || it->second.second != l.orders) {
            return false;
          }
          ++levels_seen;
        }
      }
    }
    return levels_seen == expected.size();
  }

 private:
  static constexpr std::size_t kLocates = 65536;

  struct Lvl {
    uint32_t key;  // sort key: price for bids, ~price for asks
    uint32_t orders;
    uint64_t qty;
  };
  struct SymbolBook {
    std::vector<Lvl> sides[2];  // [0] = bids, [1] = asks; each ascending by key, best at back
  };

  static std::size_t index(Side side) { return side == Side::Buy ? 0 : 1; }
  static uint32_t key_of(Side side, uint32_t price) { return side == Side::Buy ? price : ~price; }
  static uint32_t price_of(Side side, uint32_t key) { return side == Side::Buy ? key : ~key; }

  void add_to_level(std::vector<Lvl>& levels, uint32_t key, uint32_t qty) {
    // Scan from the back (the best price) to the first level whose key is not greater.
    std::size_t i = levels.size();
    while (i > 0 && levels[i - 1].key > key) {
      --i;
    }
    // i is now the insertion point, so levels.size() - i levels are better than this price.
    if (i > 0 && levels[i - 1].key == key) {
      probe_.on_level_op(LevelOp::AddExisting, levels.size() - i);
      levels[i - 1].qty += qty;
      ++levels[i - 1].orders;
      return;
    }
    probe_.on_level_op(LevelOp::AddNew, levels.size() - i);
    if (levels.size() == levels.capacity()) {
      ++level_growths_;
    }
    levels.insert(levels.begin() + static_cast<std::ptrdiff_t>(i), Lvl{key, 1, qty});
    if (levels.size() > max_levels_seen_) {
      max_levels_seen_ = levels.size();
    }
  }

  // Takes `qty` shares off the order's level; `whole_order` also drops it from the order count.
  void take_from_level(const OrderEntry& o, uint32_t qty, bool whole_order) {
    std::vector<Lvl>& levels = books_[o.locate].sides[index(o.side)];
    const uint32_t key = key_of(o.side, o.price);
    std::size_t i = levels.size();
    while (i > 0 && levels[i - 1].key != key) {
      --i;
    }
    assert(i > 0 && "order's level must exist");
    Lvl& level = levels[i - 1];
    level.qty -= qty;
    if (whole_order) {
      --level.orders;
    }
    probe_.on_level_op(level.orders == 0 ? LevelOp::ReduceRemoved : LevelOp::ReduceKept,
                       levels.size() - i);
    if (level.orders == 0) {
      levels.erase(levels.begin() + static_cast<std::ptrdiff_t>(i - 1));
    }
  }

  void add(uint64_t ref, uint16_t locate, Side side, uint32_t price, uint32_t qty) {
    if (qty == 0) {
      ++stats_.bad_add;
      return;
    }
    if (!orders_.insert(OrderEntry{ref, price, qty, locate, side})) {
      ++stats_.duplicate_ref;
      return;
    }
    add_to_level(books_[locate].sides[index(side)], key_of(side, price), qty);
  }

  void reduce(uint64_t ref, uint32_t qty) {
    OrderEntry* order = orders_.find(ref);
    if (order == nullptr) {
      ++stats_.unknown_ref;
      return;
    }
    if (qty >= order->qty) {
      if (qty > order->qty) {
        ++stats_.over_reduce;
      }
      take_from_level(*order, order->qty, true);
      orders_.erase(ref);
    } else {
      take_from_level(*order, qty, false);
      order->qty -= qty;
    }
  }

  void remove(uint64_t ref) {
    const OrderEntry* order = orders_.find(ref);
    if (order == nullptr) {
      ++stats_.unknown_ref;
      return;
    }
    take_from_level(*order, order->qty, true);
    orders_.erase(ref);
  }

  // The replacement keeps the old order's side and symbol (the message does not carry them).
  void replace(uint64_t old_ref, uint64_t new_ref, uint32_t price, uint32_t qty) {
    const OrderEntry* order = orders_.find(old_ref);
    if (order == nullptr) {
      ++stats_.unknown_ref;
      return;
    }
    const uint16_t locate = order->locate;
    const Side side = order->side;
    take_from_level(*order, order->qty, true);
    orders_.erase(old_ref);
    add(new_ref, locate, side, price, qty);
  }

  FlatOrderTable orders_;
  std::vector<SymbolBook> books_;  // indexed by stock locate
  BookStats stats_;
  std::size_t level_growths_ = 0;
  std::size_t levels_per_side_;
  std::size_t max_levels_seen_ = 0;
  [[no_unique_address]] Probe probe_;
};

using FastBook = BasicFastBook<>;

}  // namespace itchbook
