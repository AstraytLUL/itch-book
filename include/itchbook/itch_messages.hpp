// ITCH 5.0 field offsets, message sizes, and big-endian decode helpers.
//
// Design: docs/DESIGN.md, section "ITCH 5.0 parser".
// Hot-path code: written by hand (see Milestones table).
#pragma once
#include <cstdint>
#include <cstring>
#include <bit>
// assuming little-endian machines.
static_assert(std::endian::native == std::endian::little);

namespace itchbook {

  inline uint16_t read_be16(const uint8_t* message){
    uint16_t ret = 0;

    std::memcpy(&ret, message, 2);
    
    return __builtin_bswap16(ret);
  }

  inline uint32_t read_be32(const uint8_t* message){
    uint32_t ret = 0;

    std::memcpy(&ret, message, 4);
    
    return __builtin_bswap32(ret);
  }

  inline uint64_t read_be64(const uint8_t* message){
    uint64_t ret = 0;

    std::memcpy(&ret, message, 8);
    
    return __builtin_bswap64(ret);
  }

  inline uint64_t read_be48(const uint8_t* message){
    uint64_t ret = 0;

    std::memcpy(&ret, message, 6);
    ret <<= 16;
    
    return __builtin_bswap64(ret);
  }

// Field offsets are measured from the message-type byte (offset 0) and exclude the 2-byte
// length prefix that precedes each message in the sample files. Source: docs/ITCH50_REFERENCE.md.

// Message-type characters, for the parser's switch.
  namespace msg_type {
    inline constexpr uint8_t kSystemEvent = 'S', kStockDirectory = 'R', kAddOrder = 'A',
                            kAddOrderMpid = 'F', kOrderExecuted = 'E', kOrderExecutedWithPrice = 'C',
                            kOrderCancel = 'X', kOrderDelete = 'D', kOrderReplace = 'U';
  }  // namespace msg_type

  // Shared by every message type. Message bodies start at kSize.
  namespace common_header {
    inline constexpr uint16_t kMessageType = 0, kStockLocate = 1, kTrackingNumber = 3, kTimestamp = 5,
                              kSize = 11;
  }  // namespace common_header

  namespace system_event {
    inline constexpr uint16_t kEventCode = 11, kSize = 12;
  }  // namespace system_event

  namespace stock_directory {
  // Stock is 8 bytes of ASCII, space-padded. It is the only alpha field the parser reads.
    inline constexpr uint16_t kStock = 11, kStockLen = 8, kMarketCategory = 19, kFinancialStatus = 20,
                              kRoundLotSize = 21, kRoundLotsOnly = 25, kIssueClassification = 26,
                              kIssueSubType = 27, kAuthenticity = 29, kShortSaleThreshold = 30,
                              kIpoFlag = 31, kLuldReference = 32, kEtpFlag = 33, kEtpLeverage = 34,
                              kInverseIndicator = 38, kSize = 39;
  }  // namespace stock_directory

  namespace add_order {
    inline constexpr uint16_t kOrderReferenceNumber = 11, kBuySellIndicator = 19, kShares = 20,
                              kStock = 24, kPrice = 32, kSize = 36;
  }  // namespace add_order

  // Same fields as add_order, plus the attribution (MPID) at the end.
  namespace add_order_mpid {
    inline constexpr uint16_t kAttribution = 36, kSize = 40;
  }  // namespace add_order_mpid

  namespace order_executed {
    inline constexpr uint16_t kOrderReferenceNumber = 11, kExecutedShares = 19, kMatchNumber = 23,
                              kSize = 31;
  }  // namespace order_executed

  // Same fields as order_executed, plus the printable flag and execution price.
  // The book update uses the order's resting price, not kExecutionPrice.
  namespace order_executed_with_price {
    inline constexpr uint16_t kPrintable = 31, kExecutionPrice = 32, kSize = 36;
  }  // namespace order_executed_with_price

  namespace order_cancel {
    inline constexpr uint16_t kOrderReferenceNumber = 11, kCancelledShares = 19, kSize = 23;
  }  // namespace order_cancel

  namespace order_delete {
    inline constexpr uint16_t kOrderReferenceNumber = 11, kSize = 19;
  }  // namespace order_delete

  namespace order_replace {
    inline constexpr uint16_t kOriginalOrderReferenceNumber = 11, kNewOrderReferenceNumber = 19,
                            kShares = 27, kPrice = 31, kSize = 35;
  }  // namespace order_replace

}  // namespace itchbook
