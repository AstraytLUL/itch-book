// BaselineBook: std::unordered_map orders + std::map price levels (the 'before' number).
//
// Deliberately simple and obviously correct: it is the reference the optimized book is tested
// against, and the "before" in every speedup claim.
//
// Design: docs/DESIGN.md, section "Order book design".
#pragma once
#include <cstddef>
#include <cstdint>
#include <map>
#include <unordered_map>
#include <vector>

#include "itchbook/book_common.hpp"
#include "itchbook/event.hpp"

namespace itchbook {

class BaselineBook {
 public:
  BaselineBook() : books_(kLocates) {}

  void prepare_symbol(uint16_t) {}  // nothing to prepare: std::map allocates on demand

  void apply(const Event& e) {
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

  // Writes up to `n` best levels of one side into `out`, best first (highest bid, lowest ask),
  // and returns how many were written.
  std::size_t top_levels(uint16_t locate, Side side, Level* out, std::size_t n) const {
    const LevelMap& levels = side_of(books_[locate], side);
    std::size_t written = 0;
    if (side == Side::Buy) {
      for (auto it = levels.rbegin(); it != levels.rend() && written < n; ++it) {
        out[written++] = Level{it->first, it->second.qty, it->second.orders};
      }
    } else {
      for (auto it = levels.begin(); it != levels.end() && written < n; ++it) {
        out[written++] = Level{it->first, it->second.qty, it->second.orders};
      }
    }
    return written;
  }

  std::size_t order_count() const { return orders_.size(); }
  const BookStats& stats() const { return stats_; }

  // Recomputes every level from the order table and compares it with the stored levels:
  // each level total must equal the sum of its orders, and no level may be empty.
  bool check_invariants() const {
    std::vector<BookSides> expected(kLocates);
    for (const auto& [ref, order] : orders_) {
      Agg& agg = side_of(expected[order.locate], order.side)[order.price];
      agg.qty += order.qty;
      ++agg.orders;
    }
    for (std::size_t locate = 0; locate < kLocates; ++locate) {
      for (Side side : {Side::Buy, Side::Sell}) {
        const LevelMap& have = side_of(books_[locate], side);
        const LevelMap& want = side_of(expected[locate], side);
        if (have.size() != want.size()) {
          return false;
        }
        for (const auto& [price, agg] : have) {
          const auto it = want.find(price);
          if (agg.qty == 0 || agg.orders == 0 || it == want.end() || it->second.qty != agg.qty ||
              it->second.orders != agg.orders) {
            return false;
          }
        }
      }
    }
    return true;
  }

 private:
  static constexpr std::size_t kLocates = 65536;

  struct Agg {
    uint64_t qty = 0;
    uint32_t orders = 0;
  };
  using LevelMap = std::map<uint32_t, Agg>;  // ascending price: best bid is last, best ask first
  struct BookSides {
    LevelMap bids;
    LevelMap asks;
  };
  struct Order {
    uint32_t price;
    uint32_t qty;  // remaining displayed quantity
    uint16_t locate;
    Side side;
  };

  static LevelMap& side_of(BookSides& b, Side side) { return side == Side::Buy ? b.bids : b.asks; }
  static const LevelMap& side_of(const BookSides& b, Side side) {
    return side == Side::Buy ? b.bids : b.asks;
  }

  void add(uint64_t ref, uint16_t locate, Side side, uint32_t price, uint32_t qty) {
    if (qty == 0) {
      ++stats_.bad_add;
      return;
    }
    if (!orders_.emplace(ref, Order{price, qty, locate, side}).second) {
      ++stats_.duplicate_ref;
      return;
    }
    Agg& agg = side_of(books_[locate], side)[price];
    agg.qty += qty;
    ++agg.orders;
  }

  // Takes `qty` shares off a level; `whole_order` also drops the order from the level's count.
  void take_from_level(const Order& order, uint32_t qty, bool whole_order) {
    LevelMap& levels = side_of(books_[order.locate], order.side);
    const auto it = levels.find(order.price);
    it->second.qty -= qty;
    if (whole_order) {
      --it->second.orders;
    }
    if (it->second.orders == 0) {
      levels.erase(it);
    }
  }

  void reduce(uint64_t ref, uint32_t qty) {
    const auto it = orders_.find(ref);
    if (it == orders_.end()) {
      ++stats_.unknown_ref;
      return;
    }
    Order& order = it->second;
    if (qty >= order.qty) {
      if (qty > order.qty) {
        ++stats_.over_reduce;
      }
      take_from_level(order, order.qty, true);
      orders_.erase(it);
    } else {
      take_from_level(order, qty, false);
      order.qty -= qty;
    }
  }

  void remove(uint64_t ref) {
    const auto it = orders_.find(ref);
    if (it == orders_.end()) {
      ++stats_.unknown_ref;
      return;
    }
    take_from_level(it->second, it->second.qty, true);
    orders_.erase(it);
  }

  // The replacement keeps the old order's side and symbol (the message does not carry them).
  void replace(uint64_t old_ref, uint64_t new_ref, uint32_t price, uint32_t qty) {
    const auto it = orders_.find(old_ref);
    if (it == orders_.end()) {
      ++stats_.unknown_ref;
      return;
    }
    const uint16_t locate = it->second.locate;
    const Side side = it->second.side;
    take_from_level(it->second, it->second.qty, true);
    orders_.erase(it);
    add(new_ref, locate, side, price, qty);
  }

  std::vector<BookSides> books_;  // indexed by stock locate
  std::unordered_map<uint64_t, Order> orders_;
  BookStats stats_;
};

}  // namespace itchbook
