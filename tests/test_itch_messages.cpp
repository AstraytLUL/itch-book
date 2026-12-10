#include <gtest/gtest.h>

#include <cstdint>

#include "itchbook/itch_messages.hpp"

using itchbook::read_be16;
using itchbook::read_be32;
using itchbook::read_be48;
using itchbook::read_be64;

// ---------------------------------------------------------------- read_be16

TEST(read_be16, DecodesBigEndian) {
  const uint8_t buf[] = {0x01, 0x02};
  EXPECT_EQ(read_be16(buf), 0x0102);
}

TEST(read_be16, HighByteFirst) {
  // Catches a missing byteswap: a little-endian read would give 0x00FF.
  const uint8_t buf[] = {0xFF, 0x00};
  EXPECT_EQ(read_be16(buf), 0xFF00);
}

TEST(read_be16, ZeroAndMax) {
  const uint8_t zero[] = {0x00, 0x00};
  const uint8_t max[] = {0xFF, 0xFF};
  EXPECT_EQ(read_be16(zero), 0);
  EXPECT_EQ(read_be16(max), 0xFFFF);
}

TEST(read_be16, UnalignedPointer) {
  // Reading at an odd address must work (this is why we memcpy, not cast).
  const uint8_t buf[] = {0xAA, 0x12, 0x34, 0xBB};
  EXPECT_EQ(read_be16(buf + 1), 0x1234);
}

TEST(read_be16, RealLengthPrefixFromSampleFile) {
  // First two bytes of 01302019.NASDAQ_ITCH50: the S message's length prefix (12).
  const uint8_t buf[] = {0x00, 0x0c};
  EXPECT_EQ(read_be16(buf), 12);
}

// ---------------------------------------------------------------- read_be32

TEST(read_be32, DecodesBigEndian) {
  const uint8_t buf[] = {0x01, 0x02, 0x03, 0x04};
  EXPECT_EQ(read_be32(buf), 0x01020304u);
}

TEST(read_be32, HighByteFirst) {
  // A little-endian read would give 0x000000FF.
  const uint8_t buf[] = {0xFF, 0x00, 0x00, 0x00};
  EXPECT_EQ(read_be32(buf), 0xFF000000u);
}

TEST(read_be32, ZeroAndMax) {
  const uint8_t zero[] = {0x00, 0x00, 0x00, 0x00};
  const uint8_t max[] = {0xFF, 0xFF, 0xFF, 0xFF};
  EXPECT_EQ(read_be32(zero), 0u);
  EXPECT_EQ(read_be32(max), 0xFFFFFFFFu);
}

TEST(read_be32, UnalignedPointer) {
  const uint8_t buf[] = {0xAA, 0x12, 0x34, 0x56, 0x78, 0xBB};
  EXPECT_EQ(read_be32(buf + 1), 0x12345678u);
}

TEST(read_be32, MaxPriceFromSpec) {
  // The spec's maximum Price(4) is 200,000.0000, which is 0x77359400.
  const uint8_t buf[] = {0x77, 0x35, 0x94, 0x00};
  EXPECT_EQ(read_be32(buf), 2000000000u);
}

// ---------------------------------------------------------------- read_be48

TEST(read_be48, DecodesBigEndian) {
  const uint8_t buf[] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
  EXPECT_EQ(read_be48(buf), 0x010203040506ull);
}

TEST(read_be48, RealTimestampFromSampleFile) {
  // Timestamp of the first message in 01302019.NASDAQ_ITCH50: about 3.07 h after midnight.
  const uint8_t buf[] = {0x0a, 0x0a, 0x60, 0xaa, 0xdb, 0x93};
  EXPECT_EQ(read_be48(buf), 11039687760787ull);
}

TEST(read_be48, ZeroAndMax) {
  const uint8_t zero[] = {0, 0, 0, 0, 0, 0};
  const uint8_t max[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
  EXPECT_EQ(read_be48(zero), 0ull);
  EXPECT_EQ(read_be48(max), 0xFFFFFFFFFFFFull);
}

TEST(read_be48, IgnoresBytesAfterTheSixth) {
  // The top 2 bytes of the result must be zero, and bytes 6 and 7 must not leak in.
  const uint8_t buf[] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0xFF, 0xFF};
  EXPECT_EQ(read_be48(buf), 0x010203040506ull);
}

TEST(read_be48, UnalignedPointer) {
  const uint8_t buf[] = {0xAA, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0xBB};
  EXPECT_EQ(read_be48(buf + 1), 0x010203040506ull);
}

// ---------------------------------------------------------------- read_be64

TEST(read_be64, DecodesBigEndian) {
  const uint8_t buf[] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08};
  EXPECT_EQ(read_be64(buf), 0x0102030405060708ull);
}

TEST(read_be64, HighByteFirst) {
  const uint8_t buf[] = {0xFF, 0, 0, 0, 0, 0, 0, 0};
  EXPECT_EQ(read_be64(buf), 0xFF00000000000000ull);
}

TEST(read_be64, ZeroAndMax) {
  const uint8_t zero[] = {0, 0, 0, 0, 0, 0, 0, 0};
  const uint8_t max[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
  EXPECT_EQ(read_be64(zero), 0ull);
  EXPECT_EQ(read_be64(max), 0xFFFFFFFFFFFFFFFFull);
}

TEST(read_be64, UnalignedPointer) {
  const uint8_t buf[] = {0xAA, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0xBB};
  EXPECT_EQ(read_be64(buf + 1), 0x0102030405060708ull);
}
