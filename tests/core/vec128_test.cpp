#include <gtest/gtest.h>

#include "spu/types.hpp"

using spu::Vec128;

namespace {

// Byte i holds i.
constexpr Vec128 counting() {
  Vec128 v;
  for (unsigned i = 0; i < 16; ++i) v.set_u8(i, static_cast<std::uint8_t>(i));
  return v;
}

}  // namespace

// Lanes are big-endian whatever the host (also checked at compile time).
static_assert(counting().u32(0) == 0x00010203u);
static_assert(counting().preferred_u16() == 0x0203u);

TEST(Vec128, DefaultIsZero) { EXPECT_EQ(Vec128{}, Vec128::from_words(0, 0, 0, 0)); }

TEST(Vec128, LanesReadMostSignificantFirst) {
  const Vec128 v = counting();
  EXPECT_EQ(v.u8(0), 0x00);
  EXPECT_EQ(v.u8(15), 0x0F);
  EXPECT_EQ(v.u16(0), 0x0001);
  EXPECT_EQ(v.u16(7), 0x0E0F);
  EXPECT_EQ(v.u32(3), 0x0C0D0E0Fu);
  EXPECT_EQ(v.u64(0), 0x0001020304050607ull);
  EXPECT_EQ(v.u64(1), 0x08090A0B0C0D0E0Full);
}

TEST(Vec128, PreferredSlotsAreWord0Halfword1Byte3) {
  const Vec128 v = Vec128::from_words(0xAABBCCDD, 0x11111111, 0x22222222, 0x33333333);
  EXPECT_EQ(v.preferred_u32(), 0xAABBCCDDu);
  EXPECT_EQ(v.preferred_u16(), 0xCCDD);
  EXPECT_EQ(v.preferred_u8(), 0xDD);
}

TEST(Vec128, SettersWriteBigEndianAndOnlyTheirLane) {
  Vec128 v;
  v.set_u16(1, 0xBEEF);
  v.set_u32(2, 0x80000001);
  EXPECT_EQ(v, Vec128::from_words(0x0000BEEF, 0, 0x80000001, 0));
  EXPECT_EQ(v.u8(2), 0xBE);
  EXPECT_EQ(v.u8(8), 0x80);
  v.set_u64(1, 0xFEDCBA9876543210ull);
  EXPECT_EQ(v, Vec128::from_words(0x0000BEEF, 0, 0xFEDCBA98, 0x76543210));
}

TEST(Vec128, BitZeroIsTheMostSignificant) {
  Vec128 v;
  v.set_bit(0, true);
  v.set_bit(31, true);
  v.set_bit(127, true);
  EXPECT_EQ(v, Vec128::from_words(0x80000001, 0, 0, 1));
  EXPECT_TRUE(v.bit(0));
  EXPECT_FALSE(v.bit(1));
  v.set_bit(0, false);
  EXPECT_EQ(v.u32(0), 1u);
}
