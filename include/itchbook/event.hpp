// 32-byte POD normalized event {order_ref, new_ref, qty, price, index, locate, type, side},
// ordered largest field first so the struct has no padding.
//
// Design: docs/DESIGN.md, section "ITCH 5.0 parser".
// Hot-path code: written by hand (see Milestones table).
#pragma once
#include <cstdint>

namespace itchbook {

enum class Side : uint8_t { Buy, Sell };

// Symbol is not an order event: it carries a stock-directory entry (just the locate) so the book
// can prepare per-symbol storage. It travels the same path as order events, which keeps the book
// owned by a single thread in threaded mode.
enum class EventType : uint8_t { Invalid, Add, Execute, Cancel, Delete, Replace, Symbol };

struct Event {
  uint64_t order_ref, new_ref;  // 16 bytes
  uint32_t qty, price, index;   // 12 bytes
  uint16_t locate;              // 2 bytes
  EventType type;               // 1 byte
  Side side;                    // 1 byte
};
static_assert(sizeof(Event) == 32);  // Event must stay exactly 32 bytes

}  // namespace itchbook
