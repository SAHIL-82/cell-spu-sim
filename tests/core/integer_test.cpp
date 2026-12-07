// Expected values follow the SPU ISA v1.2 definitions.
#include <gtest/gtest.h>

#include "support/spu_harness.hpp"

using namespace spu;
using namespace spu::test;
using enum spu::Opcode;

namespace {
constexpr std::uint32_t kMax = 0x7FFFFFFF, kMin = 0x80000000, kAll = 0xFFFFFFFF;
Vec128 w(std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d) {
  return Vec128::from_words(a, b, c, d);
}
}  // namespace

TEST(Constants, AllForms) {
  EXPECT_EQ(eval_ri16(i_il, -2), splat32(0xFFFFFFFE));
  EXPECT_EQ(eval_ri16(i_il, 0x7FFF), splat32(0x7FFF));
  EXPECT_EQ(eval_ri16(i_ilh, 0xABCD), splat16(0xABCD));
  EXPECT_EQ(eval_ri16(i_ilhu, 0xABCD), splat32(0xABCD0000));
  Harness h;
  h.step(enc::ri18(i_ila, 5, 0x3FFFF));
  EXPECT_EQ(h.spe.gpr[5], splat32(0x3FFFF));
  EXPECT_EQ(eval_ri16(i_iohl, 0x8001, w(0x12340000, 0, kAll, 0xFFFF0000)),
            w(0x12348001, 0x8001, kAll, 0xFFFF8001));
  EXPECT_EQ(eval_ri16(i_fsmbi, 0x8001),
            w(0xFF000000, 0, 0, 0x000000FF));
}

TEST(AddSubtract, BoundariesWrap) {
  const Vec128 a = w(0, 1, kAll, kMax);
  EXPECT_EQ(eval_rr(i_a, a, splat32(1)), w(1, 2, 0, kMin));
  EXPECT_EQ(eval_rr(i_a, splat32(kMin), splat32(kMin)), splat32(0));
  EXPECT_EQ(eval_ri10(i_ai, a, -1), w(kAll, 0, 0xFFFFFFFE, 0x7FFFFFFE));
  // subtract from: RB - RA, and immediate - RA
  EXPECT_EQ(eval_rr(i_sf, splat32(1), w(0, 1, kMin, 5)), w(kAll, 0, kMax, 4));
  EXPECT_EQ(eval_ri10(i_sfi, a, 0), w(0, kAll, 1, 0x80000001));
  // halfwords do not carry into each other
  EXPECT_EQ(eval_rr(i_ah, splat32(0x0000FFFF), splat32(0x00000001)), splat32(0));
  EXPECT_EQ(eval_ri10(i_ahi, splat16(0x7FFF), 1), splat16(0x8000));
  EXPECT_EQ(eval_rr(i_sfh, splat16(1), splat16(0)), splat16(0xFFFF));
  EXPECT_EQ(eval_ri10(i_sfhi, splat16(1), -1), splat16(0xFFFE));
}

TEST(Extended, CarryAndActiveLowBorrow) {
  const Vec128 a = w(kAll, 1, 0, kMin);
  const Vec128 b = w(1, 1, 0, kMin);
  EXPECT_EQ(eval_rr(i_cg, a, b), w(1, 0, 0, 1));
  // bg is 1 when RB >= RA (no borrow)
  EXPECT_EQ(eval_rr(i_bg, w(1, 5, 0, 7), w(0, 5, kAll, 6)), w(0, 1, 1, 0));
  // Only bit 31 of each RT word is the carry in; the rest of RT is ignored.
  const Vec128 carry_in = w(0xFFFFFFFE, 1, 0xFFFFFFFF, 0);
  EXPECT_EQ(eval_rr(i_addx, splat32(2), splat32(3), carry_in), w(5, 6, 6, 5));
  EXPECT_EQ(eval_rr(i_cgx, splat32(kAll), splat32(0), carry_in), w(0, 1, 1, 0));
  // sfx = RB - RA - (1 - bit)
  EXPECT_EQ(eval_rr(i_sfx, splat32(2), splat32(10), carry_in), w(7, 8, 8, 7));
  // bgx: with bit 1 compare >=, with bit 0 compare >
  EXPECT_EQ(eval_rr(i_bgx, splat32(5), splat32(5), carry_in), w(0, 1, 1, 0));
  EXPECT_EQ(eval_rr(i_bgx, splat32(5), splat32(6), carry_in), splat32(1));
}

// 128-bit add and subtract built the way compilers do it, against known values.
TEST(Extended, QuadwordCarryAndBorrowChains) {
  for (const bool subtract : {false, true}) {
    Harness h;
    // a = 2^96 (add: 2^96 - 1), b = 1
    h.spe.gpr[1] = subtract ? w(1, 0, 0, 0) : w(0, kAll, kAll, kAll);
    h.spe.gpr[2] = w(0, 0, 0, 1);
    const Opcode generate = subtract ? i_bg : i_cg;
    const Opcode extended_generate = subtract ? i_bgx : i_cgx;
    // For subtraction, RA is the subtrahend ($2) and RB the minuend ($1).
    const unsigned x = subtract ? 2 : 1, y = subtract ? 1 : 2;
    h.step(enc::rr(generate, 3, x, y));
    // Move each word's carry to the next more significant word; the new
    // least-significant slot gets "no carry" (0) or "no borrow" (1).
    const auto shift_carry = [&](unsigned reg) {
      h.step(enc::ri7(i_shlqbyi, reg, reg, 4));
      if (subtract) h.spe.gpr[reg].set_u32(3, 1);
    };
    shift_carry(3);
    for (int round = 0; round < 3; ++round) {
      h.step(enc::rr(i_or, 4, 3, 3));
      h.step(enc::rr(extended_generate, 4, x, y));
      shift_carry(4);
      h.step(enc::rr(i_or, 3, 4, 4));
    }
    h.step(enc::rr(subtract ? i_sfx : i_addx, 3, x, y));
    EXPECT_EQ(h.spe.gpr[3], subtract ? w(0, kAll, kAll, kAll) : w(1, 0, 0, 0)) << subtract;
  }
}

TEST(Multiply, HalfwordSelectionAndExtension) {
  // left half = 0x8000 (-32768), right half = 0xFFFF (-1)
  const Vec128 a = splat32(0x8000FFFF);
  const Vec128 b = splat32(0x00030002);
  EXPECT_EQ(eval_rr(i_mpy, a, b), splat32(0xFFFFFFFE));        // -1 * 2
  EXPECT_EQ(eval_rr(i_mpyu, a, b), splat32(0x0001FFFE));       // 65535 * 2
  EXPECT_EQ(eval_ri10(i_mpyi, a, -2), splat32(2));             // -1 * -2
  EXPECT_EQ(eval_ri10(i_mpyui, a, -1), splat32(0xFFFE0001));   // 65535 * 65535
  EXPECT_EQ(eval_rr(i_mpyhh, a, b), splat32(0xFFFE8000));      // -32768 * 3
  EXPECT_EQ(eval_rr(i_mpyhhu, a, b), splat32(0x00018000));     // 32768 * 3
  EXPECT_EQ(eval_rr(i_mpyhha, a, b, splat32(0x10000)), splat32(0xFFFF8000));
  EXPECT_EQ(eval_rr(i_mpyhhau, a, b, splat32(1)), splat32(0x00018001));
  // mpyh: left half of RA times right half of RB, shifted up 16
  EXPECT_EQ(eval_rr(i_mpyh, splat32(0x00030000), splat32(0x00000005)), splat32(0x000F0000));
  EXPECT_EQ(eval_rr(i_mpyh, a, b), splat32(0));                // 0x8000*2 << 16
  // mpys: high half of the signed product, sign-extended
  EXPECT_EQ(eval_rr(i_mpys, splat32(0x4000), splat32(0x4000)), splat32(0x1000));
  EXPECT_EQ(eval_rr(i_mpys, splat32(0xC000), splat32(0x4000)), splat32(0xFFFFF000));
  EXPECT_EQ(eval_rr(i_mpy, splat32(0x8000), splat32(0x8000)), splat32(0x40000000));
  EXPECT_EQ(eval_rrr(i_mpya, splat32(0xFFFF), splat32(2), splat32(1)), splat32(0xFFFFFFFF));
}

TEST(Multiply, ThirtyTwoBitEmulationFromTheIsaProgrammingNote) {
  const std::uint32_t values[] = {0, 1, kAll, kMax, kMin, 0x12345678, 0x0001FFFF};
  for (const std::uint32_t x : values)
    for (const std::uint32_t y : values) {
      const Vec128 t1 = eval_rr(i_mpyh, splat32(x), splat32(y));
      const Vec128 t2 = eval_rr(i_mpyh, splat32(y), splat32(x));
      const Vec128 t3 = eval_rr(i_mpyu, splat32(x), splat32(y));
      EXPECT_EQ(eval_rr(i_a, eval_rr(i_a, t1, t2), t3), splat32(x * y)) << x << "*" << y;
    }
}

TEST(Bytes, ExtendCountAverage) {
  EXPECT_EQ(eval_rr(i_xsbh, splat32(0x12807F7F)), splat32(0xFF80007F));
  EXPECT_EQ(eval_rr(i_xshw, w(0x12348000, 0x7FFF, 0xFFFF, 0)), w(0xFFFF8000, 0x7FFF, kAll, 0));
  EXPECT_EQ(eval_rr(i_xswd, w(5, kMin, 5, kMax)), w(kAll, kMin, 0, kMax));
  EXPECT_EQ(eval_rr(i_clz, w(0, 1, kAll, 0x00010000)), w(32, 31, 0, 15));
  EXPECT_EQ(eval_rr(i_cntb, splat32(0x00FF0180)), splat32(0x00080101));
  EXPECT_EQ(eval_rr(i_avgb, splat8(0xFF), splat8(0xFF)), splat8(0xFF));
  EXPECT_EQ(eval_rr(i_avgb, splat8(0), splat8(1)), splat8(1));  // rounds up
  EXPECT_EQ(eval_rr(i_absdb, splat8(0), splat8(0xFF)), splat8(0xFF));
  EXPECT_EQ(eval_rr(i_absdb, splat8(200), splat8(50)), splat8(150));
  // RB's byte sum goes left, RA's right
  EXPECT_EQ(eval_rr(i_sumb, ramp(0), splat8(0xFF)),
            w(0x03FC0006, 0x03FC0016, 0x03FC0026, 0x03FC0036));
  EXPECT_EQ(eval_rr(i_orx, w(1, 2, 4, kMin)), w(kMin | 7, 0, 0, 0));
}

TEST(Gather, ElementZeroBecomesTheTopBit) {
  EXPECT_EQ(eval_rr(i_gb, w(1, 0, 2, 3)), w(0b1001, 0, 0, 0));
  Vec128 h;
  h.set_u16(0, 1);
  h.set_u16(7, 1);
  h.set_u16(1, 0xFFFE);
  EXPECT_EQ(eval_rr(i_gbh, h), w(0x81, 0, 0, 0));
  EXPECT_EQ(eval_rr(i_gbb, ramp(0)), w(0x5555, 0, 0, 0));
}

TEST(SelectMask, UsesTheRightmostBitsOfThePreferredSlot) {
  EXPECT_EQ(eval_rr(i_fsm, splat32(0xFFFFFFF9)), w(kAll, 0, 0, kAll));
  EXPECT_EQ(eval_rr(i_fsmh, w(0xFFFFFF81, 0, 0, 0)), w(0xFFFF0000, 0, 0, 0x0000FFFF));
  EXPECT_EQ(eval_rr(i_fsmb, w(0xFFFF8001, 0, 0, 0)), w(0xFF000000, 0, 0, 0x000000FF));
}

TEST(Logical, AllForms) {
  const std::uint32_t x = 0xFF00F0F0, y = 0x0FF0FF00;
  const Vec128 a = splat32(x), b = splat32(y);
  EXPECT_EQ(eval_rr(i_and, a, b), splat32(x & y));
  EXPECT_EQ(eval_rr(i_andc, a, b), splat32(0xF000'00F0));
  EXPECT_EQ(eval_rr(i_or, a, b), splat32(0xFFF0'FFF0));
  EXPECT_EQ(eval_rr(i_orc, a, b), splat32(0xFF0F'F0FF));
  EXPECT_EQ(eval_rr(i_xor, a, b), splat32(0xF0F0'0FF0));
  EXPECT_EQ(eval_rr(i_eqv, a, b), splat32(0x0F0F'F00F));
  EXPECT_EQ(eval_rr(i_nand, a, b), splat32(0xF0FF'0FFF));
  EXPECT_EQ(eval_rr(i_nor, a, b), splat32(0x000F'000F));
  EXPECT_EQ(eval_ri10(i_andi, a, -16), splat32(x & 0xFFFFFFF0));
  EXPECT_EQ(eval_ri10(i_ori, a, 0x1FF), splat32(x | 0x1FF));
  EXPECT_EQ(eval_ri10(i_xori, a, -1), splat32(~x));
  EXPECT_EQ(eval_ri10(i_andhi, a, -256), splat32(0xFF00F000));
  EXPECT_EQ(eval_ri10(i_orhi, a, 1), splat32(0xFF01F0F1));
  EXPECT_EQ(eval_ri10(i_xorhi, a, -1), splat32(~x));
  // byte immediates use the low 8 bits of I10
  EXPECT_EQ(eval_ri10(i_andbi, a, 0x30F), splat32(0x0F000000));
  EXPECT_EQ(eval_ri10(i_orbi, a, 0x30F), splat32(0xFF0FFFFF));
  EXPECT_EQ(eval_ri10(i_xorbi, a, 0x3FF), splat32(~x));
  // selb: RC bit 0 selects RA, 1 selects RB
  EXPECT_EQ(eval_rrr(i_selb, a, b, splat32(0xFFFF0000)), splat32(0x0FF0F0F0));
}

TEST(Compare, SignedLogicalAndEqualAtEveryWidth) {
  const Vec128 a = w(kMin, kMax, kAll, 0);
  const Vec128 zero{};
  EXPECT_EQ(eval_rr(i_cgt, a, zero), w(0, kAll, 0, 0));
  EXPECT_EQ(eval_rr(i_clgt, a, zero), w(kAll, kAll, kAll, 0));
  EXPECT_EQ(eval_rr(i_ceq, a, splat32(kAll)), w(0, 0, kAll, 0));
  EXPECT_EQ(eval_ri10(i_cgti, a, -1), w(0, kAll, 0, kAll));
  EXPECT_EQ(eval_ri10(i_clgti, a, -1), splat32(0));  // immediate sign-extends, then unsigned
  EXPECT_EQ(eval_ri10(i_ceqi, a, -1), w(0, 0, kAll, 0));
  EXPECT_EQ(eval_rr(i_cgth, splat32(0x80007FFF), zero), splat32(0x0000FFFF));
  EXPECT_EQ(eval_rr(i_clgth, splat32(0x80007FFF), zero), splat32(0xFFFFFFFF));
  EXPECT_EQ(eval_rr(i_ceqh, splat32(0x00010000), zero), splat32(0x0000FFFF));
  EXPECT_EQ(eval_ri10(i_cgthi, splat32(0x80007FFF), -1), splat32(0x0000FFFF));
  EXPECT_EQ(eval_ri10(i_clgthi, splat32(0xFFFF0000), -2), splat32(0xFFFF0000));
  EXPECT_EQ(eval_ri10(i_ceqhi, splat32(0xFFFF0000), -1), splat32(0xFFFF0000));
  EXPECT_EQ(eval_rr(i_cgtb, splat32(0x807F01FF), zero), splat32(0x00FFFF00));
  EXPECT_EQ(eval_rr(i_clgtb, splat32(0x807F00FF), zero), splat32(0xFFFF00FF));
  EXPECT_EQ(eval_rr(i_ceqb, splat32(0x807F00FF), zero), splat32(0x0000FF00));
  EXPECT_EQ(eval_ri10(i_cgtbi, splat32(0x807F01FF), 0x300), splat32(0x00FFFF00));
  EXPECT_EQ(eval_ri10(i_clgtbi, splat32(0x807F0001), 0x37F), splat32(0xFF000000));
  EXPECT_EQ(eval_ri10(i_ceqbi, splat32(0x7F000000), 0x37F), splat32(0xFF000000));
}
