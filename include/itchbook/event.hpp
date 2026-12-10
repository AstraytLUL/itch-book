// 32-byte POD normalized event {type, side, locate, order_ref, new_ref, price, qty, index}.
//
// Design: docs/DESIGN.md, section "ITCH 5.0 parser".
// Hot-path code: written by hand (see Milestones table).
#pragma once
#include <cstdint>

namespace itchbook {

  enum class Side : uint8_t{
    Buy,
    Sell
  };

  enum class EventType : uint8_t{
    Invalid,
    Add,
    Execute,
    Cancel,
    Delete,
    Replace
  };

  struct Event{
    uint64_t order_ref, new_ref;    // 16 bytes
    uint32_t qty, price, index;     // 12 bytes
    uint16_t locate;                // 2 bytes
    EventType type;                 // 1 byte
    Side side;                      // 1 byte
  };
  static_assert(sizeof(Event) == 32); // Event must stay exactly 32 bytes

}  // namespace itchbook
