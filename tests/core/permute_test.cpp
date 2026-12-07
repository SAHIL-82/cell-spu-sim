// The oracles below transcribe the ISA v1.2 pseudocode bit by bit (bit 0 is the
// most significant), independently of the implementation's host shifts.
#include <gtest/gtest.h>

#include "support/spu_harness.hpp"

using namespace spu;
using namespace spu::test;
using enum spu::Opcode;

namespace {

enum class Kind { Shift, Rotate, Mask, Algebraic };

// One element of `width` bits. `s` is the already-masked count of the ISA.
std::uint32_t element(Kind kind, std::uint32_t t, unsigned width, unsigned s) {
  const auto bit = [&](unsigned b) { return (t >> (width - 1 - b)) & 1u; };
  std::uint32_t r = 0;
  for (unsigned b = 0; b < width; ++b) {
    std::uint32_t v = 0;
    if (kind == Kind::Shift) v = b + s < width ? bit(b + s) : 0;
    if (kind == Kind::Rotate) v = bit((b + s) % width);
    if (kind == Kind::Mask) v = b >= s ? bit(b - s) : 0;
    if (kind == Kind::Algebraic) v = b >= s ? bit(b - s) : bit(0);
    r = (r << 1) | v;
  }
  return r;
}

// `modulus_mask` is the count mask printed in the ISA entry.
std::uint32_t count_of(Kind kind, std::uint32_t raw, std::uint32_t modulus_mask) {
  const bool negated = kind == Kind::Mask || kind == Kind::Algebraic;
  return (negated ? 0u - raw : raw) & modulus_mask;
}

constexpr std::int32_t kCounts[] = {0,  1,  2,   3,   7,   8,   9,   15,  16,  17,  24,  31, 32,
                                    33, 47, 48,  63,  64,  127, 128, 255, -1,  -2,  -7,  -8, -9,
                                    -15, -16, -17, -31, -32, -33, -63, -64};
constexpr std::uint32_t kPatterns[] = {0,          1,          0xFFFFFFFF, 0x7FFFFFFF,
                                       0x80000000, 0x80017FFE, 0xDEADBEEF};

struct ElementCase {
  Opcode by_register, by_immediate;
  Kind kind;
  unsigned width;
  std::uint32_t mask;
};
constexpr ElementCase kElementCases[] = {
    {i_shl, i_shli, Kind::Shift, 32, 0x3F},      {i_rot, i_roti, Kind::Rotate, 32, 0x1F},
    {i_rotm, i_rotmi, Kind::Mask, 32, 0x3F},     {i_rotma, i_rotmai, Kind::Algebraic, 32, 0x3F},
    {i_shlh, i_shlhi, Kind::Shift, 16, 0x1F},    {i_roth, i_rothi, Kind::Rotate, 16, 0x0F},
    {i_rothm, i_rothmi, Kind::Mask, 16, 0x1F},   {i_rotmah, i_rotmahi, Kind::Algebraic, 16, 0x1F}};

}  // namespace

TEST(ElementShifts, RegisterAndImmediateCountsMatchTheIsaPseudocode) {
  for (const ElementCase& c : kElementCases) {
    for (const std::uint32_t pattern : kPatterns) {
      for (const std::int32_t count : kCounts) {
        const auto raw = static_cast<std::uint32_t>(count);
        const std::uint32_t s = count_of(c.kind, raw, c.mask);
        Vec128 a = splat32(pattern), expected, b;
        if (c.width == 32) {
          expected = splat32(element(c.kind, pattern, 32, s));
          b = splat32(raw);
        } else {
          for (unsigned i = 0; i < 8; ++i)
            expected.set_u16(i, static_cast<std::uint16_t>(element(c.kind, a.u16(i), 16, s)));
          b = splat16(raw);
        }
        ASSERT_EQ(eval_rr(c.by_register, a, b), expected)
            << insn_info(c.by_register).mnemonic << " " << pattern << " by " << count;
        if (count >= -64 && count <= 63) {
          ASSERT_EQ(eval_ri7(c.by_immediate, a, count), expected)
              << insn_info(c.by_immediate).mnemonic << " " << pattern << " by " << count;
        }
      }
    }
  }
}

TEST(ElementShifts, NoHostModuloMasking) {
  EXPECT_EQ(eval_ri7(i_shli, splat32(1), 32), splat32(0));
  EXPECT_EQ(eval_ri7(i_shlhi, splat32(0x00010001), 16), splat32(0));
  EXPECT_EQ(eval_ri7(i_rotmi, splat32(0x80000000), -31), splat32(1));
  EXPECT_EQ(eval_ri7(i_rotmi, splat32(0x80000000), -32), splat32(0));
  EXPECT_EQ(eval_ri7(i_rotmai, splat32(0x80000000), -32), splat32(0xFFFFFFFF));
  EXPECT_EQ(eval_ri7(i_rotmai, splat32(0x80000000), -63), splat32(0xFFFFFFFF));
  EXPECT_EQ(eval_ri7(i_rotmahi, splat16(0x8000), -16), splat16(0xFFFF));
  EXPECT_EQ(eval_ri7(i_rotmi, splat32(0x1234), 0), splat32(0x1234));
}

TEST(ElementShifts, EachSlotHasItsOwnCount) {
  EXPECT_EQ(eval_rr(i_shl, splat32(1), Vec128::from_words(0, 1, 31, 32)),
            Vec128::from_words(1, 2, 0x80000000, 0));
}

TEST(QuadwordShifts, EveryCountMatchesTheIsaPseudocode) {
  Vec128 a = Vec128::from_words(0x80FFEE01, 0x23456789, 0xABCDEF10, 0x7F000003);

  // result bit/byte b = source b+s (left) or b-s (right)
  const auto bits_expected = [&](Kind kind, unsigned s) {
    Vec128 r;
    for (unsigned b = 0; b < 128; ++b) {
      bool v = false;
      if (kind == Kind::Shift) v = b + s < 128 && a.bit(b + s);
      if (kind == Kind::Rotate) v = a.bit((b + s) % 128);
      if (kind == Kind::Mask) v = b >= s && a.bit(b - s);
      r.set_bit(b, v);
    }
    return r;
  };
  const auto bytes_expected = [&](Kind kind, unsigned s) {
    Vec128 r;
    for (unsigned b = 0; b < 16; ++b) {
      std::uint8_t v = 0;
      if (kind == Kind::Shift && b + s < 16) v = a.u8(b + s);
      if (kind == Kind::Rotate) v = a.u8((b + s) % 16);
      if (kind == Kind::Mask && b >= s) v = a.u8(b - s);
      r.set_u8(b, v);
    }
    return r;
  };
  const auto rb = [](std::uint32_t preferred) {
    // other words must be ignored
    return Vec128::from_words(preferred, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF);
  };

  for (std::uint32_t n = 0; n < 512; ++n) {
    const std::uint32_t low3 = n & 7;
    EXPECT_EQ(eval_rr(i_shlqbi, a, rb(n)), bits_expected(Kind::Shift, low3)) << n;
    EXPECT_EQ(eval_rr(i_rotqbi, a, rb(n)), bits_expected(Kind::Rotate, low3)) << n;
    EXPECT_EQ(eval_rr(i_rotqmbi, a, rb(n)), bits_expected(Kind::Mask, (0 - n) & 7)) << n;
    EXPECT_EQ(eval_rr(i_shlqby, a, rb(n)), bytes_expected(Kind::Shift, n & 31)) << n;
    EXPECT_EQ(eval_rr(i_rotqby, a, rb(n)), bytes_expected(Kind::Rotate, n & 15)) << n;
    EXPECT_EQ(eval_rr(i_rotqmby, a, rb(n)), bytes_expected(Kind::Mask, (0 - n) & 31)) << n;
    const std::uint32_t bytes_field = (n >> 3) & 31;  // bits 24..28
    EXPECT_EQ(eval_rr(i_shlqbybi, a, rb(n)), bytes_expected(Kind::Shift, bytes_field)) << n;
    EXPECT_EQ(eval_rr(i_rotqbybi, a, rb(n)), bytes_expected(Kind::Rotate, bytes_field & 15)) << n;
    EXPECT_EQ(eval_rr(i_rotqmbybi, a, rb(n)),
              bytes_expected(Kind::Mask, (0 - bytes_field) & 31))
        << n;
  }
  for (int i = -64; i < 64; ++i) {
    const auto n = static_cast<std::uint32_t>(i);
    EXPECT_EQ(eval_ri7(i_shlqbii, a, i), bits_expected(Kind::Shift, n & 7)) << i;
    EXPECT_EQ(eval_ri7(i_rotqbii, a, i), bits_expected(Kind::Rotate, n & 7)) << i;
    EXPECT_EQ(eval_ri7(i_rotqmbii, a, i), bits_expected(Kind::Mask, (0 - n) & 7)) << i;
    EXPECT_EQ(eval_ri7(i_shlqbyi, a, i), bytes_expected(Kind::Shift, n & 31)) << i;
    EXPECT_EQ(eval_ri7(i_rotqbyi, a, i), bytes_expected(Kind::Rotate, n & 15)) << i;
    EXPECT_EQ(eval_ri7(i_rotqmbyi, a, i), bytes_expected(Kind::Mask, (0 - n) & 31)) << i;
  }
}

TEST(QuadwordShifts, RotqmbybiNegatesTheFieldNotTheRegister) {
  // Preferred word 0x79: field 15, count (0 - 15) & 31 = 17, so zero.
  // Negating the register first would have shifted by 16 or less.
  EXPECT_EQ(eval_rr(i_rotqmbybi, ramp(1), splat32(0x79)), Vec128{});
  // Word 0xF9: field 31, count 1.
  Vec128 expected;
  for (unsigned i = 1; i < 16; ++i) expected.set_u8(i, static_cast<std::uint8_t>(i));
  EXPECT_EQ(eval_rr(i_rotqmbybi, ramp(1), splat32(0xF9)), expected);
}

TEST(Shufb, AllFourControlRanges) {
  const Vec128 a = ramp(0x00), b = ramp(0x10);
  Vec128 control, expected;
  const std::pair<int, int> cases[16] = {
      {0x00, 0x00}, {0x0F, 0x0F}, {0x10, 0x10}, {0x1F, 0x1F},  // select RA, RB
      {0x20, 0x00}, {0x7F, 0x1F}, {0x45, 0x05},                // low 5 bits only
      {0x80, 0x00}, {0xBF, 0x00}, {0x9F, 0x00},                // zero
      {0xC0, 0xFF}, {0xDF, 0xFF},                              // ones
      {0xE0, 0x80}, {0xFF, 0x80}, {0xE5, 0x80},                // 0x80
      {0x11, 0x11}};
  for (unsigned i = 0; i < 16; ++i) {
    control.set_u8(i, static_cast<std::uint8_t>(cases[i].first));
    expected.set_u8(i, static_cast<std::uint8_t>(cases[i].second));
  }
  EXPECT_EQ(eval_rrr(i_shufb, a, b, control), expected);
}

TEST(InsertionControls, MatchTheIsaMasks) {
  const auto d_form = [](Opcode op, std::uint32_t sp, int imm) {
    return eval_ri7(op, splat32(sp), imm);
  };
  const auto x_form = [](Opcode op, std::uint32_t a, std::uint32_t b) {
    return eval_rr(op, splat32(a), splat32(b));
  };
  const auto base = [] { return ramp(0x10); };

  for (std::uint32_t address = 0; address < 32; ++address) {
    Vec128 byte = base(), half = base(), word = base(), dword = base();
    byte.set_u8(address & 15, 0x03);
    half.set_u16((address & 14) / 2, 0x0203);
    word.set_u32((address & 12) / 4, 0x00010203);
    dword.set_u64((address & 8) / 8, 0x0001020304050607);
    EXPECT_EQ(d_form(i_cbd, address + 5, -5), byte) << address;
    EXPECT_EQ(d_form(i_chd, address, 0), half) << address;
    EXPECT_EQ(d_form(i_cwd, address, 0), word) << address;
    EXPECT_EQ(d_form(i_cdd, address - 3, 3), dword) << address;
    EXPECT_EQ(x_form(i_cbx, address, 0), byte);
    EXPECT_EQ(x_form(i_chx, 0, address), half);
    EXPECT_EQ(x_form(i_cwx, address - 100, 100), word);
    EXPECT_EQ(x_form(i_cdx, 0xFFFFFFFF, address + 1), dword);
  }
}

// The mask feeds shufb: the scalar from RA's preferred slot replaces one element.
TEST(InsertionControls, InsertIntoAQuadword) {
  const Vec128 target = ramp(0xA0);
  const Vec128 scalar = Vec128::from_words(0x11223344, 0x55667788, 0, 0);
  const auto insert = [&](Opcode op, int at) {
    return eval_rrr(i_shufb, scalar, target, eval_ri7(op, Vec128{}, at));
  };
  Vec128 e = target;
  e.set_u8(6, 0x44);
  EXPECT_EQ(insert(i_cbd, 6), e);
  e = target;
  e.set_u16(3, 0x3344);
  EXPECT_EQ(insert(i_chd, 6), e);
  e = target;
  e.set_u32(2, 0x11223344);
  EXPECT_EQ(insert(i_cwd, 8), e);
  e = target;
  e.set_u64(1, 0x1122334455667788);
  EXPECT_EQ(insert(i_cdd, 8), e);
}
