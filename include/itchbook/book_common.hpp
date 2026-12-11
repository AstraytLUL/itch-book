// Types shared by both book implementations, so their output can be compared directly.
//
// Design: docs/DESIGN.md, section "Order book design".
#pragma once
#include <cstddef>
#include <cstdint>

#include "itchbook/event.hpp"

namespace itchbook {

// One aggregated price level: the total displayed quantity and the number of orders at a price.
struct Level {
  uint32_t price = 0;
  uint64_t qty = 0;
  uint32_t orders = 0;

  friend bool operator==(const Level&, const Level&) = default;
};

// Counts of events the book could not apply as given. A clean replay of a real day should leave
// every field at 0, so a non-zero value points at a bug in the parser or the book.
struct BookStats {
  uint64_t unknown_ref = 0;    // execute, cancel, delete or replace for an order we do not hold
  uint64_t over_reduce = 0;    // execute or cancel for more shares than the order had left
  uint64_t duplicate_ref = 0;  // add (or replace target) with an order reference already in use
  uint64_t bad_add = 0;        // add with zero quantity
  uint64_t invalid_event = 0;  // event of type Invalid

  friend bool operator==(const BookStats&, const BookStats&) = default;
};

// Adapts a book to the parser's handler interface. Stock directory entries let the book prepare
// per-symbol storage while the day's directory is read, before any order arrives, by sending it
// a Symbol event.
template <typename Book>
struct BookHandler {
  Book& book;

  void on_event(const Event& e) { book.apply(e); }
  void on_stock(uint16_t locate, const uint8_t*) {
    Event e{};
    e.type = EventType::Symbol;
    e.locate = locate;
    book.apply(e);
  }
};

}  // namespace itchbook
