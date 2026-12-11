// SpscQueue: bounded, wait-free, single-producer single-consumer ring buffer.
//
// One thread may call try_push, and one other thread may call try_pop / try_pop_n. Nothing else
// is shared, so no locks or read-modify-write operations are needed.
//
//  * Storage is a power-of-two array allocated once; slot = index & (Capacity - 1).
//  * `tail_` (next slot to write) is owned by the producer and `head_` (next slot to read) by the
//    consumer. Both only ever increase; the difference is the fill level, so wraparound of the
//    64-bit counters is not a practical concern.
//  * Each side loads its own index relaxed, the other side's with acquire, and publishes its own
//    with release. The release store of `tail_` makes the slot write visible to the consumer that
//    acquires it, and the release store of `head_` hands the slot back to the producer. No
//    seq_cst is needed: each index has a single writer and no order between the two is required.
//  * Each side caches the other's index and reloads the shared one only when the queue looks full
//    (producer) or empty (consumer), which removes most cross-core cache-line transfers.
//  * Every index and its cached copy sit on their own cache line to avoid false sharing.
//
// Design: docs/DESIGN.md, section "SPSC ring buffer".
#pragma once
#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <type_traits>

namespace itchbook {

inline constexpr std::size_t kCacheLine = 64;

template <typename T, std::size_t Capacity>
class SpscQueue {
  static_assert(std::has_single_bit(Capacity), "capacity must be a power of two");
  static_assert(std::is_trivially_copyable_v<T>, "slots are copied with plain assignment");

 public:
  SpscQueue() : slots_(new T[Capacity]) {}

  SpscQueue(const SpscQueue&) = delete;
  SpscQueue& operator=(const SpscQueue&) = delete;

  static constexpr std::size_t capacity() { return Capacity; }

  // Producer only. Returns false if the queue is full.
  bool try_push(const T& value) {
    const uint64_t tail = tail_.load(std::memory_order_relaxed);
    if (tail - cached_head_ == Capacity) {
      cached_head_ = head_.load(std::memory_order_acquire);
      if (tail - cached_head_ == Capacity) {
        return false;
      }
    }
    slots_[tail & kMask] = value;
    tail_.store(tail + 1, std::memory_order_release);
    return true;
  }

  // Consumer only. Returns false if the queue is empty.
  bool try_pop(T& out) { return try_pop_n(&out, 1) == 1; }

  // Consumer only. Moves up to `max` items into `out` and returns how many were moved; the shared
  // `head_` is published once per call, not once per item.
  std::size_t try_pop_n(T* out, std::size_t max) {
    const uint64_t head = head_.load(std::memory_order_relaxed);
    uint64_t available = cached_tail_ - head;
    if (available == 0) {
      cached_tail_ = tail_.load(std::memory_order_acquire);
      available = cached_tail_ - head;
      if (available == 0) {
        return 0;
      }
    }
    const std::size_t n = static_cast<std::size_t>(std::min<uint64_t>(available, max));
    for (std::size_t i = 0; i < n; ++i) {
      out[i] = slots_[(head + i) & kMask];
    }
    head_.store(head + n, std::memory_order_release);
    return n;
  }

 private:
  static constexpr uint64_t kMask = Capacity - 1;

  // Producer-owned cache line.
  alignas(kCacheLine) std::atomic<uint64_t> tail_{0};
  uint64_t cached_head_ = 0;

  // Consumer-owned cache line.
  alignas(kCacheLine) std::atomic<uint64_t> head_{0};
  uint64_t cached_tail_ = 0;

  // The slots are a separate allocation, so they never share a line with the indices above.
  alignas(kCacheLine) std::unique_ptr<T[]> slots_;
};

}  // namespace itchbook
