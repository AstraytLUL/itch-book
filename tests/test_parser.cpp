#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

#include "itchbook/event.hpp"
#include "itchbook/parser.hpp"

using itchbook::Event;
using itchbook::parse;
using itchbook::ParseResult;
using itchbook::ParseStatus;

namespace {

// Minimal handler for parser tests: counts the callbacks it receives.
// on_event gets every book-relevant message, on_stock gets every stock directory entry.
struct CountingHandler {
  std::size_t events = 0;
  std::size_t stocks = 0;

  void on_event(const Event&) { ++events; }
  void on_stock(uint16_t /*locate*/, const uint8_t* /*symbol*/) { ++stocks; }
};

}  // namespace

// Placeholder: confirms the header compiles on its own. Replace with real tests.
TEST(parser, HeaderCompiles) {
  SUCCEED();
}

TEST(parser, EmptyBuffer) {
  // Size 0 means the pointer is never read, so a one-byte array is just a valid address.
  const uint8_t buf[1] = {0};
  CountingHandler handler;

  const ParseResult result = parse(buf, 0, handler);

  EXPECT_EQ(result.status, ParseStatus::Ok);
  EXPECT_EQ(result.messages, 0u);
  EXPECT_EQ(result.bytes_consumed, 0u);
  EXPECT_EQ(handler.events, 0u);
  EXPECT_EQ(handler.stocks, 0u);
}

// ---------------------------------------------------------------------------
// Framing tests. Bytes below are real messages from 01302019.NASDAQ_ITCH50
// (`xxd -i -l 14 file` and `xxd -i -s 14 -l 41 file`). Each message is a 2-byte big-endian
// length followed by that many bytes, so the S message is 2 + 12 = 14 bytes in the file.
// ---------------------------------------------------------------------------

namespace {

using Bytes = std::vector<uint8_t>;

// System Event ('S', event code 'O'): length prefix 12, 14 bytes in total.
const Bytes kSystemEvent = {0x00, 0x0c, 0x53, 0x00, 0x00, 0x00, 0x00,
                            0x0a, 0x0a, 0x60, 0xaa, 0xdb, 0x93, 0x4f};

// Stock Directory ('R', locate 1, symbol "A"): length prefix 39, 41 bytes in total.
const Bytes kStockDirectory = {0x00, 0x27, 0x52, 0x00, 0x01, 0x00, 0x00, 0x0a, 0x4a, 0x4c, 0xee,
                               0x55, 0x99, 0x41, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x4e,
                               0x20, 0x00, 0x00, 0x00, 0x64, 0x4e, 0x43, 0x5a, 0x20, 0x50, 0x4e,
                               0x20, 0x31, 0x4e, 0x00, 0x00, 0x00, 0x00, 0x4e};

// An unknown type ('Z') with a 3-byte body: the parser must skip it using the length prefix.
const Bytes kUnknownType = {0x00, 0x04, 0x5a, 0x01, 0x02, 0x03};

Bytes concat(std::initializer_list<Bytes> parts) {
  Bytes out;
  for (const Bytes& part : parts) {
    out.insert(out.end(), part.begin(), part.end());
  }
  return out;
}

Bytes first_bytes(const Bytes& bytes, std::size_t count) {
  return Bytes(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(count));
}

}  // namespace

TEST(parser, SingleSystemEvent) {
  // S is not a book update, so the handler sees nothing, but the message is still counted.
  const Bytes buf = kSystemEvent;
  CountingHandler handler;

  const ParseResult result = parse(buf.data(), buf.size(), handler);

  EXPECT_EQ(result.status, ParseStatus::Ok);
  EXPECT_EQ(result.messages, 1u);
  EXPECT_EQ(result.bytes_consumed, 14u);
  EXPECT_EQ(handler.events, 0u);
}

TEST(parser, TwoMessagesBackToBack) {
  // Does not check handler.stocks: decoding R into on_stock comes in a later step.
  const Bytes buf = concat({kSystemEvent, kStockDirectory});
  CountingHandler handler;

  const ParseResult result = parse(buf.data(), buf.size(), handler);

  EXPECT_EQ(result.status, ParseStatus::Ok);
  EXPECT_EQ(result.messages, 2u);
  EXPECT_EQ(result.bytes_consumed, 55u);
  EXPECT_EQ(handler.events, 0u);
}

TEST(parser, UnknownTypeIsSkippedByLength) {
  // The message after the unknown one must still be found, which proves the skip distance is right.
  const Bytes buf = concat({kUnknownType, kSystemEvent});
  CountingHandler handler;

  const ParseResult result = parse(buf.data(), buf.size(), handler);

  EXPECT_EQ(result.status, ParseStatus::Ok);
  EXPECT_EQ(result.messages, 2u);
  EXPECT_EQ(result.bytes_consumed, 20u);
  EXPECT_EQ(handler.events, 0u);
}

TEST(parser, TruncatedSingleMessageAtEveryCutPoint) {
  // Cutting the 14-byte S message anywhere (inside the length prefix, or inside the body)
  // must report Truncated and consume nothing.
  for (std::size_t cut = 1; cut < kSystemEvent.size(); ++cut) {
    SCOPED_TRACE(cut);
    const Bytes buf = first_bytes(kSystemEvent, cut);
    CountingHandler handler;

    const ParseResult result = parse(buf.data(), buf.size(), handler);

    EXPECT_EQ(result.status, ParseStatus::Truncated);
    EXPECT_EQ(result.messages, 0u);
    EXPECT_EQ(result.bytes_consumed, 0u);
    EXPECT_EQ(handler.events, 0u);
  }
}

TEST(parser, TruncatedAfterAGoodMessage) {
  // One complete message, then 5 bytes of the next one. The parser must keep its place:
  // report the good message and point at the start of the broken one.
  const Bytes buf = concat({kSystemEvent, first_bytes(kStockDirectory, 5)});
  CountingHandler handler;

  const ParseResult result = parse(buf.data(), buf.size(), handler);

  EXPECT_EQ(result.status, ParseStatus::Truncated);
  EXPECT_EQ(result.messages, 1u);
  EXPECT_EQ(result.bytes_consumed, 14u);
}

TEST(parser, ZeroLengthIsMalformed) {
  // A length of 0 leaves no room for the type byte, so it must stop and not read the next prefix.
  const Bytes buf = {0x00, 0x00, 0x53, 0x00};
  CountingHandler handler;

  const ParseResult result = parse(buf.data(), buf.size(), handler);

  EXPECT_EQ(result.status, ParseStatus::Malformed);
  EXPECT_EQ(result.messages, 0u);
  EXPECT_EQ(result.bytes_consumed, 0u);
}

TEST(parser, ZeroLengthAfterAGoodMessage) {
  const Bytes buf = concat({kSystemEvent, Bytes{0x00, 0x00}});
  CountingHandler handler;

  const ParseResult result = parse(buf.data(), buf.size(), handler);

  EXPECT_EQ(result.status, ParseStatus::Malformed);
  EXPECT_EQ(result.messages, 1u);
  EXPECT_EQ(result.bytes_consumed, 14u);
}

// ---------------------------------------------------------------------------
// Decoding tests: one real message of each handled type from 01302019.NASDAQ_ITCH50, with the
// expected values decoded independently (Python `int.from_bytes`) from the same bytes.
// ---------------------------------------------------------------------------

namespace {

using itchbook::EventType;
using itchbook::Side;

// Remembers every event and stock entry it receives.
struct RecordingHandler {
  std::vector<Event> events;
  std::vector<uint16_t> stock_locates;
  std::vector<std::string> stock_symbols;

  void on_event(const Event& e) { events.push_back(e); }
  void on_stock(uint16_t locate, const uint8_t* symbol) {
    stock_locates.push_back(locate);
    stock_symbols.emplace_back(reinterpret_cast<const char*>(symbol), 8);
  }
};

Bytes from_hex(const std::string& hex) {
  Bytes out;
  for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
    out.push_back(static_cast<uint8_t>(std::stoi(hex.substr(i, 2), nullptr, 16)));
  }
  return out;
}

// Parses one hex-encoded message (including its length prefix) and expects exactly one event.
Event parse_one_event(const std::string& hex) {
  const Bytes buf = from_hex(hex);
  RecordingHandler handler;
  const ParseResult result = parse(buf.data(), buf.size(), handler);
  EXPECT_EQ(result.status, ParseStatus::Ok);
  EXPECT_EQ(result.bytes_consumed, buf.size());
  EXPECT_EQ(handler.events.size(), 1u);
  return handler.events.empty() ? Event{} : handler.events.front();
}

}  // namespace

TEST(parser_decode, AddOrder) {
  const Event e = parse_one_event(
      "00244101e400000d18c2eb224b000000000000232d5300000258415247582020202000105dd8");
  EXPECT_EQ(e.type, EventType::Add);
  EXPECT_EQ(e.side, Side::Sell);
  EXPECT_EQ(e.locate, 484u);
  EXPECT_EQ(e.order_ref, 9005u);
  EXPECT_EQ(e.qty, 600u);
  EXPECT_EQ(e.price, 1072600u);  // 107.2600
  EXPECT_EQ(e.new_ref, 0u);
  EXPECT_EQ(e.index, 0u);
}

TEST(parser_decode, AddOrderWithMpidIsAlsoAnAdd) {
  const Event e = parse_one_event(
      "002846220300000d18c449143a000000000000177453000000645a565a5a54202020000249f04c45484d");
  EXPECT_EQ(e.type, EventType::Add);
  EXPECT_EQ(e.side, Side::Sell);
  EXPECT_EQ(e.locate, 8707u);
  EXPECT_EQ(e.order_ref, 6004u);
  EXPECT_EQ(e.qty, 100u);
  EXPECT_EQ(e.price, 150000u);
}

TEST(parser_decode, OrderExecuted) {
  const Event e =
      parse_one_event("001f45217d00020d18c9b2926c00000000000000e000000051000000000000440d");
  EXPECT_EQ(e.type, EventType::Execute);
  EXPECT_EQ(e.locate, 8573u);
  EXPECT_EQ(e.order_ref, 224u);
  EXPECT_EQ(e.qty, 81u);
  EXPECT_EQ(e.price, 0u);
}

TEST(parser_decode, OrderExecutedWithPriceIsAlsoAnExecute) {
  // The execution price (710500) is deliberately not copied into the event.
  const Event e = parse_one_event(
      "0024431a8500011c8c63dd59fd000000000053119700000064000000000000b9e74e000ad764");
  EXPECT_EQ(e.type, EventType::Execute);
  EXPECT_EQ(e.locate, 6789u);
  EXPECT_EQ(e.order_ref, 5443991u);
  EXPECT_EQ(e.qty, 100u);
  EXPECT_EQ(e.price, 0u);
}

TEST(parser_decode, OrderCancel) {
  const Event e = parse_one_event("001758146c00000d18c6a4ce940000000000005b73000001f4");
  EXPECT_EQ(e.type, EventType::Cancel);
  EXPECT_EQ(e.locate, 5228u);
  EXPECT_EQ(e.order_ref, 23411u);
  EXPECT_EQ(e.qty, 500u);
}

TEST(parser_decode, OrderDelete) {
  const Event e = parse_one_event("001344207e00000d18c399a2d900000000000003b8");
  EXPECT_EQ(e.type, EventType::Delete);
  EXPECT_EQ(e.locate, 8318u);
  EXPECT_EQ(e.order_ref, 952u);
  EXPECT_EQ(e.qty, 0u);
}

TEST(parser_decode, OrderReplace) {
  const Event e =
      parse_one_event("00235517c000000d18c4e93eb8000000000000029300000000000038e3000006400005c238");
  EXPECT_EQ(e.type, EventType::Replace);
  EXPECT_EQ(e.locate, 6080u);
  EXPECT_EQ(e.order_ref, 659u);  // the old reference
  EXPECT_EQ(e.new_ref, 14563u);
  EXPECT_EQ(e.qty, 1600u);
  EXPECT_EQ(e.price, 377400u);
}

TEST(parser_decode, StockDirectoryGoesToOnStock) {
  const Bytes buf = from_hex(
      "002752000300000a4a4d07016f41414155202020205020000000644e514920504e203259000000014e");
  RecordingHandler handler;
  const ParseResult result = parse(buf.data(), buf.size(), handler);

  EXPECT_EQ(result.status, ParseStatus::Ok);
  EXPECT_EQ(handler.events.size(), 0u);
  ASSERT_EQ(handler.stock_locates.size(), 1u);
  EXPECT_EQ(handler.stock_locates[0], 3u);
  EXPECT_EQ(handler.stock_symbols[0], "AAAU    ");
}

TEST(parser_decode, EventIndexIsThePositionInTheFile) {
  // S (index 0, skipped), unknown type (index 1, skipped), delete (index 2): the delete's event
  // must carry index 2 even though only one event was delivered.
  const Bytes buf =
      concat({kSystemEvent, kUnknownType, from_hex("001344207e00000d18c399a2d900000000000003b8")});
  RecordingHandler handler;
  const ParseResult result = parse(buf.data(), buf.size(), handler);

  EXPECT_EQ(result.messages, 3u);
  ASSERT_EQ(handler.events.size(), 1u);
  EXPECT_EQ(handler.events[0].index, 2u);
}

TEST(parser_decode, WrongLengthForAKnownTypeIsMalformed) {
  // A delete message must be 19 bytes; this one claims 18.
  Bytes buf = from_hex("001244207e00000d18c399a2d900000000000003");
  RecordingHandler handler;
  const ParseResult result = parse(buf.data(), buf.size(), handler);

  EXPECT_EQ(result.status, ParseStatus::Malformed);
  EXPECT_EQ(result.messages, 0u);
  EXPECT_EQ(result.bytes_consumed, 0u);
  EXPECT_TRUE(handler.events.empty());
}

TEST(parser_decode, InvalidSideIsMalformed) {
  // Real add message with the side byte (offset 19 in the body) changed from 'S' to 'X'.
  const Bytes good =
      from_hex("00244101e400000d18c2eb224b000000000000232d5300000258415247582020202000105dd8");
  Bytes bad = good;
  bad[2 + 19] = 'X';
  RecordingHandler handler;
  const ParseResult result = parse(bad.data(), bad.size(), handler);

  EXPECT_EQ(result.status, ParseStatus::Malformed);
  EXPECT_TRUE(handler.events.empty());
}
