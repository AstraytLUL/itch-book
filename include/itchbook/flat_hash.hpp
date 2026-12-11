// FlatOrderTable: open-addressing hash table from order reference to order, for the hot path.
//
// Linear probing, power-of-two capacity, entries stored inline in one array, and backward-shift
// deletion (no tombstones, so lookups never degrade as orders come and go). Grows by doubling
// when the load factor would pass 50%; every growth is counted so a run can show it never
// happened after startup.
//
// Design: docs/DESIGN.md, section "Order book design".
#pragma once
#include <bit>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "itchbook/event.hpp"

namespace itchbook {

struct OrderEntry {
  uint64_t ref;     // order reference (the key); kEmptyRef marks a free slot
  uint32_t price;   // resting price
  uint32_t qty;     // remaining displayed quantity
  uint16_t locate;  // symbol
  Side side;
};
static_assert(sizeof(OrderEntry) == 24);

class FlatOrderTable {
 public:
  static constexpr uint64_t kEmptyRef = UINT64_MAX;  // real references never reach this

  // `min_capacity` is rounded up to a power of two (at least 16). To stay under 50% load,
  // pass about twice the largest number of simultaneously open orders.
  explicit FlatOrderTable(std::size_t min_capacity) {
    allocate(std::bit_ceil(min_capacity < 16 ? 16 : min_capacity));
  }

  std::size_t size() const { return size_; }
  std::size_t capacity() const { return slots_.size(); }
  std::size_t rehashes() const { return rehashes_; }

  // Pointers returned by find() and the like are invalidated by any insert or erase.
  OrderEntry* find(uint64_t ref) {
    for (std::size_t i = home(ref);; i = (i + 1) & mask_) {
      if (slots_[i].ref == ref) {
        return &slots_[i];
      }
      if (slots_[i].ref == kEmptyRef) {
        return nullptr;
      }
    }
  }
  const OrderEntry* find(uint64_t ref) const {
    return const_cast<FlatOrderTable*>(this)->find(ref);
  }

  // Returns false (and changes nothing) if the reference is already present.
  bool insert(const OrderEntry& entry) {
    if ((size_ + 1) * 2 > slots_.size()) {
      grow();
    }
    std::size_t i = home(entry.ref);
    while (slots_[i].ref != kEmptyRef) {
      if (slots_[i].ref == entry.ref) {
        return false;
      }
      i = (i + 1) & mask_;
    }
    slots_[i] = entry;
    ++size_;
    return true;
  }

  // Returns false if the reference is not present.
  bool erase(uint64_t ref) {
    OrderEntry* hit = find(ref);
    if (hit == nullptr) {
      return false;
    }
    std::size_t hole = static_cast<std::size_t>(hit - slots_.data());
    // Backward-shift deletion: walk the cluster after the hole and pull back every entry whose
    // home position does not lie in the cyclic range (hole, j], so it stays reachable.
    std::size_t j = hole;
    for (;;) {
      j = (j + 1) & mask_;
      if (slots_[j].ref == kEmptyRef) {
        break;
      }
      const std::size_t k = home(slots_[j].ref);
      const bool stays = hole <= j ? (hole < k && k <= j) : (hole < k || k <= j);
      if (!stays) {
        slots_[hole] = slots_[j];
        hole = j;
      }
    }
    slots_[hole].ref = kEmptyRef;
    --size_;
    return true;
  }

  // Calls f(const OrderEntry&) for every live entry, in table order.
  template <typename F>
  void for_each(F&& f) const {
    for (const OrderEntry& slot : slots_) {
      if (slot.ref != kEmptyRef) {
        f(slot);
      }
    }
  }

 private:
  // Fibonacci hashing: order references are nearly sequential, and the multiply spreads them.
  std::size_t home(uint64_t ref) const {
    return static_cast<std::size_t>((ref * 0x9E3779B97F4A7C15ull) >> shift_);
  }

  void allocate(std::size_t capacity) {
    slots_.assign(capacity, OrderEntry{kEmptyRef, 0, 0, 0, Side::Buy});
    mask_ = capacity - 1;
    shift_ = 64 - static_cast<unsigned>(std::countr_zero(capacity));
    size_ = 0;
  }

  void grow() {
    std::vector<OrderEntry> old = std::move(slots_);
    allocate(old.size() * 2);
    for (const OrderEntry& e : old) {
      if (e.ref != kEmptyRef) {
        insert(e);
      }
    }
    ++rehashes_;
  }

  std::vector<OrderEntry> slots_;
  std::size_t mask_ = 0;
  unsigned shift_ = 0;
  std::size_t size_ = 0;
  std::size_t rehashes_ = 0;
};

}  // namespace itchbook
