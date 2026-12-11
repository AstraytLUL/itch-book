// mmap'd file reader and templated switch dispatch on the message type byte.
//
// Design: docs/DESIGN.md, section "ITCH 5.0 parser".
// Hot-path code: written by hand (see Milestones table).
#pragma once
#include <cstddef>
#include <cstdint>

#include "itchbook/event.hpp"
#include "itchbook/itch_messages.hpp"

namespace itchbook {

enum class ParseStatus : uint8_t {
  Ok,         // consumed the whole buffer, ending exactly on a message boundary
  Truncated,  // a message (or its length prefix) runs past the end of the buffer
  Malformed   // a message has an impossible length, or an invalid field value
};

struct ParseResult {
  ParseStatus status = ParseStatus::Ok;
  uint64_t messages = 0;           // messages read, counting skipped types; next event index
  std::size_t bytes_consumed = 0;  // offset from `data` where parsing stopped
};

namespace detail {

inline constexpr std::size_t kLengthPrefixSize = 2;

// Body length the spec gives for each handled type, or 0 for types the parser skips.
inline constexpr std::size_t expected_size(uint8_t type) {
  switch (type) {
    case msg_type::kSystemEvent:
      return system_event::kSize;
    case msg_type::kStockDirectory:
      return stock_directory::kSize;
    case msg_type::kAddOrder:
      return add_order::kSize;
    case msg_type::kAddOrderMpid:
      return add_order_mpid::kSize;
    case msg_type::kOrderExecuted:
      return order_executed::kSize;
    case msg_type::kOrderExecutedWithPrice:
      return order_executed_with_price::kSize;
    case msg_type::kOrderCancel:
      return order_cancel::kSize;
    case msg_type::kOrderDelete:
      return order_delete::kSize;
    case msg_type::kOrderReplace:
      return order_replace::kSize;
    default:
      return 0;
  }
}

inline bool decode_side(uint8_t wire, Side& out) {
  if (wire == 'B') {
    out = Side::Buy;
    return true;
  }
  if (wire == 'S') {
    out = Side::Sell;
    return true;
  }
  return false;
}

// Decodes one message body at `msg` (starting at the type byte, `len` bytes long) and calls the
// handler. Returns false if the message is malformed. The caller has already checked that `len`
// bytes are readable.
template <typename Handler>
inline bool dispatch(const uint8_t* msg, std::size_t len, uint32_t index, Handler& handler) {
  const uint8_t type = msg[common_header::kMessageType];
  const std::size_t expected = expected_size(type);
  if (expected != 0 && len != expected) {
    return false;
  }

  Event e{};  // zero-initialized, so fields a message does not carry stay 0
  e.index = index;
  e.locate = read_be16(msg + common_header::kStockLocate);

  switch (type) {
    case msg_type::kStockDirectory:
      handler.on_stock(e.locate, msg + stock_directory::kStock);
      return true;

    case msg_type::kAddOrder:
    case msg_type::kAddOrderMpid:  // the MPID attribution is not needed to build the book
      e.type = EventType::Add;
      e.order_ref = read_be64(msg + add_order::kOrderReferenceNumber);
      if (!decode_side(msg[add_order::kBuySellIndicator], e.side)) {
        return false;
      }
      e.qty = read_be32(msg + add_order::kShares);
      e.price = read_be32(msg + add_order::kPrice);
      break;

    case msg_type::kOrderExecuted:
    case msg_type::kOrderExecutedWithPrice:
      // The book reduces the order at its resting price, so the execution price is not used.
      e.type = EventType::Execute;
      e.order_ref = read_be64(msg + order_executed::kOrderReferenceNumber);
      e.qty = read_be32(msg + order_executed::kExecutedShares);
      break;

    case msg_type::kOrderCancel:
      e.type = EventType::Cancel;
      e.order_ref = read_be64(msg + order_cancel::kOrderReferenceNumber);
      e.qty = read_be32(msg + order_cancel::kCancelledShares);
      break;

    case msg_type::kOrderDelete:
      e.type = EventType::Delete;
      e.order_ref = read_be64(msg + order_delete::kOrderReferenceNumber);
      break;

    case msg_type::kOrderReplace:
      e.type = EventType::Replace;
      e.order_ref = read_be64(msg + order_replace::kOriginalOrderReferenceNumber);
      e.new_ref = read_be64(msg + order_replace::kNewOrderReferenceNumber);
      e.qty = read_be32(msg + order_replace::kShares);
      e.price = read_be32(msg + order_replace::kPrice);
      break;

    default:  // S and every type we do not model: counted, not delivered
      return true;
  }

  handler.on_event(e);
  return true;
}

}  // namespace detail

// Walks `size` bytes at `data`, a sequence of 2-byte big-endian length prefixes each followed by
// one ITCH message, and calls the handler for every book-relevant message:
//   handler.on_event(const Event&)
//   handler.on_stock(uint16_t locate, const uint8_t* symbol)   // symbol: 8 space-padded bytes
// The handler is taken by reference so its state survives the call. Stops at the first message
// that is truncated or malformed; `bytes_consumed` then points at the start of that message.
template <typename Handler>
ParseResult parse(const uint8_t* data, std::size_t size, Handler& handler) {
  ParseResult result;
  std::size_t cur = 0;

  while (cur < size) {
    // Comparisons are written as "bytes left >= needed" so they cannot overflow.
    if (size - cur < detail::kLengthPrefixSize) {
      result.status = ParseStatus::Truncated;
      break;
    }
    const std::size_t len = read_be16(data + cur);
    if (len == 0) {  // no room for the type byte
      result.status = ParseStatus::Malformed;
      break;
    }
    if (size - cur - detail::kLengthPrefixSize < len) {
      result.status = ParseStatus::Truncated;
      break;
    }
    if (!detail::dispatch(data + cur + detail::kLengthPrefixSize, len,
                          static_cast<uint32_t>(result.messages), handler)) {
      result.status = ParseStatus::Malformed;
      break;
    }
    cur += detail::kLengthPrefixSize + len;
    ++result.messages;
  }

  result.bytes_consumed = cur;
  return result;
}

}  // namespace itchbook
