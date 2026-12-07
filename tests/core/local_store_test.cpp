#include <gtest/gtest.h>

#include <array>
#include <set>

#include "spu/local_store.hpp"

using spu::LocalStore;
using spu::SubArrayRange;
using spu::Vec128;

namespace {
const Vec128 kPattern = Vec128::from_words(0x00010203, 0x04050607, 0x08090A0B, 0x0C0D0E0F);
}

TEST(LocalStore, Is256KbZeroedWithDefaultLimit) {
  const LocalStore ls;
  EXPECT_EQ(ls.bytes().size(), 262144u);
  EXPECT_EQ(ls.lslr(), 0x3FFFFu);
  for (const std::uint8_t b : ls.bytes()) ASSERT_EQ(b, 0);
}

TEST(LocalStore, QuadAccessIgnoresLowFourBits) {
  LocalStore ls;
  ls.write_quad(0x123F, kPattern);
  EXPECT_EQ(ls.bytes()[0x1230], 0x00);
  EXPECT_EQ(ls.bytes()[0x123F], 0x0F);
  for (std::uint32_t ea = 0x1230; ea < 0x1240; ++ea) EXPECT_EQ(ls.read_quad(ea), kPattern);
  EXPECT_EQ(ls.read_quad(0x1240), Vec128{});
}

TEST(LocalStore, QuadAddressWrapsAtTheLimit) {
  LocalStore ls;
  EXPECT_EQ(ls.quad_address(0x40000), 0u);
  EXPECT_EQ(ls.quad_address(0xFFFFFFFF), 0x3FFF0u);
  ls.write_quad(0xFFFFFFFF, kPattern);  // last quadword, no overrun
  EXPECT_EQ(ls.read_quad(0x3FFF0), kPattern);
}

TEST(LocalStore, SmallerLimitAliasesAddresses) {
  LocalStore ls;
  ls.set_lslr(0x0FFF);
  ls.write_quad(0x1010, kPattern);
  EXPECT_EQ(ls.read_quad(0x0010), kPattern);
  EXPECT_EQ(ls.bytes()[0x1010], 0);
}

TEST(LocalStore, LimitCannotExceedTheArray) {
  LocalStore ls;
  ls.set_lslr(0xFFFFFFFF);
  EXPECT_EQ(ls.lslr(), 0x3FFFFu);
}

TEST(LocalStore, WordReadIsBigEndianAndAligned) {
  LocalStore ls;
  ls.write_quad(0x100, kPattern);
  EXPECT_EQ(ls.read_u32(0x104), 0x04050607u);
  EXPECT_EQ(ls.read_u32(0x107), 0x04050607u);
}

TEST(LocalStore, ByteRangesWrapAtTheLimit) {
  LocalStore ls;
  const std::array<std::uint8_t, 4> in{1, 2, 3, 4};
  ls.write_bytes(0x3FFFE, in);
  EXPECT_EQ(ls.bytes()[0x3FFFF], 2);
  EXPECT_EQ(ls.bytes()[0], 3);
  std::array<std::uint8_t, 4> out{};
  ls.read_bytes(0x3FFFE, out);
  EXPECT_EQ(out, in);
}

TEST(LsArrays, QuadwordsActivateFourSubArraysAndLinesSixteen) {
  EXPECT_EQ(spu::ls_quad_subarrays(0), (SubArrayRange{0, 4}));
  EXPECT_EQ(spu::ls_line_subarrays(0), (SubArrayRange{0, 16}));
  EXPECT_EQ(spu::ls_quad_subarrays(0x3FFF0), (SubArrayRange{124, 4}));
  EXPECT_EQ(spu::ls_line_subarrays(0x3FF80), (SubArrayRange{112, 16}));
}

TEST(LsArrays, FourBanksAndEveryQuadwordSetInsideItsLineSet) {
  std::set<unsigned> used;
  for (std::uint32_t a = 0; a < spu::kLsSize; a += 16) {
    const SubArrayRange q = spu::ls_quad_subarrays(a);
    const SubArrayRange line = spu::ls_line_subarrays(a);
    ASSERT_GE(q.first, line.first);
    ASSERT_LE(q.first + q.count, line.first + line.count);
    ASSERT_EQ(q.first / spu::kLsSubArraysPerBank, spu::ls_bank(a));
    used.insert(q.first);
  }
  EXPECT_EQ(used.size() * 4, spu::kLsBanks * spu::kLsSubArraysPerBank);  // all 128
}
