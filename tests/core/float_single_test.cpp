// Extended-range single precision, estimates and conversions. Expected values
// are from SPU ISA v1.2 chapter 9 (worked by hand) or from the exact model in
// support/exact_model.hpp.
#include <gtest/gtest.h>

#include <cstdint>

#include "spu/encoder.hpp"
#include "support/exact_model.hpp"
#include "support/float_harness.hpp"

namespace spu::test {
namespace {

using enum Opcode;

constexpr std::uint32_t kOne = 0x3F800000, kNegOne = 0xBF800000, kTwo = 0x40000000;
constexpr std::uint32_t kHalf = 0x3F000000, kSmin = 0x00800000, kSmaxP = 0x7FFFFFFF;
constexpr std::uint32_t kSmaxN = 0xFFFFFFFF, kFltMax = 0x7F7FFFFF, kNegZero = 0x80000000;
constexpr std::uint32_t kOvf = 4, kUnf = 2, kDiff = 1;

struct Sp {
  std::uint32_t value;
  std::uint32_t flags;  // slot 0
};
Sp rr(Opcode op, std::uint32_t a, std::uint32_t b = 0) {
  const FpRun r = fp_step(enc::rr(op, kT, kA, kB), splat32(a), splat32(b));
  return {r.rt.u32(0), r.fpscr.u32(0) & 7};
}
Sp rrr(Opcode op, std::uint32_t a, std::uint32_t b, std::uint32_t c) {
  const FpRun r = fp_step(enc::rrr(op, kT, kA, kB, kC), splat32(a), splat32(b), splat32(c));
  return {r.rt.u32(0), r.fpscr.u32(0) & 7};
}
#define EXPECT_SP(expr, v, f)        \
  do {                               \
    const Sp got = (expr);           \
    EXPECT_EQ(got.value, (v));       \
    EXPECT_EQ(got.flags, (f));       \
  } while (false)

TEST(Single, ZeroResultsArePositive) {
  EXPECT_SP(rr(i_fa, kNegZero, kNegZero), 0u, 0u);
  EXPECT_SP(rr(i_fs, kNegZero, 0), 0u, 0u);
  EXPECT_SP(rr(i_fm, kNegOne, 0), 0u, 0u);
  EXPECT_SP(rr(i_fm, kNegZero, kNegZero), 0u, 0u);
  EXPECT_SP(rr(i_fa, kOne, kNegOne), 0u, 0u);
  EXPECT_SP(rrr(i_fnms, kNegZero, kOne, kNegZero), 0u, 0u);
  EXPECT_SP(rrr(i_fms, kOne, kOne, kOne), 0u, 0u);
}

TEST(Single, DenormalOperandsAreZeroAndFlagDiff) {
  EXPECT_SP(rr(i_fa, 0x007FFFFF, kOne), kOne, kDiff);
  EXPECT_SP(rr(i_fm, 0x807FFFFF, kSmaxP), 0u, kDiff);
  EXPECT_SP(rrr(i_fma, kOne, kOne, 0x00000001), kOne, kDiff);
}

TEST(Single, ExponentFfIsANumberAndOverflowSaturates) {
  EXPECT_SP(rr(i_fa, 0x7F800000, 0), 0x7F800000u, kDiff);        // not infinity
  EXPECT_SP(rr(i_fm, 0x7F800000, kHalf), 0x7F000000u, kDiff);    // 2^128 / 2
  EXPECT_SP(rr(i_fa, kFltMax, kFltMax), kSmaxP, kDiff);          // exactly Smax
  EXPECT_SP(rr(i_fa, kSmaxP, kSmaxP), kSmaxP, kOvf | kDiff);
  EXPECT_SP(rr(i_fm, kSmaxN, kTwo), kSmaxN, kOvf | kDiff);
  // Overflow is judged before rounding: Smax plus anything.
  EXPECT_SP(rr(i_fa, kSmaxP, kOne), kSmaxP, kOvf | kDiff);
  EXPECT_SP(rr(i_fs, kSmaxP, kOne), 0x7FFFFFFEu, kDiff);
}

TEST(Single, UnderflowGivesPositiveZero) {
  EXPECT_SP(rr(i_fm, kSmin, kHalf), 0u, kUnf | kDiff);
  EXPECT_SP(rr(i_fm, kSmin | kNegZero, kHalf), 0u, kUnf | kDiff);
  EXPECT_SP(rr(i_fm, kSmin, kOne), kSmin, 0u);
  // The product is exact and unbounded: Smin - Smin^2 is below Smin.
  EXPECT_SP(rrr(i_fnms, kSmin, kSmin, kSmin), 0u, kUnf | kDiff);
  EXPECT_SP(rrr(i_fma, kSmin, kSmin, kOne), kOne, 0u);
}

TEST(Single, TruncatesTowardZeroWhateverTheRoundingMode) {
  constexpr std::uint32_t kTiny = 0x33000000;  // 2^-25
  EXPECT_SP(rr(i_fa, kOne, kTiny), kOne, 0u);
  EXPECT_SP(rr(i_fs, kOne, kTiny), 0x3F7FFFFFu, 0u);
  EXPECT_SP(rr(i_fs, kNegOne, kTiny), kNegOne, 0u);
  EXPECT_SP(rr(i_fs, kOne, kSmin), 0x3F7FFFFFu, 0u);  // a very distant subtrahend
  for (std::uint32_t modes = 0; modes < 16; ++modes) {
    const FpRun r = fp_step(enc::rr(i_fa, kT, kA, kB), splat32(kOne), splat32(0x33C00000), {}, {},
                            Vec128::from_words(modes << 8, 0, 0, 0));
    EXPECT_EQ(r.rt.u32(0), kOne) << modes;
  }
}

TEST(Single, FusedOperationsKeepTheExactProduct) {
  constexpr std::uint32_t kA1 = 0x3F800001;  // 1 + 2^-23
  EXPECT_SP(rr(i_fm, kA1, kA1), 0x3F800002u, 0u);
  EXPECT_SP(rrr(i_fms, kA1, kA1, 0x3F800002), 0x28800000u, 0u);   // 2^-46
  EXPECT_SP(rrr(i_fnms, kA1, kA1, 0x3F800002), 0xA8800000u, 0u);  // -2^-46
  // A product beyond Smax can cancel back into range: 2^129 - Smax = 2^105.
  EXPECT_SP(rrr(i_fms, 0x7F800000, kTwo, kSmaxP), 0x74000000u, kDiff);
}

TEST(Single, SlotsAreIndependentAndFlagsGoToTheirOwnWord) {
  const FpRun r =
      fp_step(enc::rr(i_fm, kT, kA, kB), Vec128::from_words(kOne, kSmaxP, kSmin, 1),
              Vec128::from_words(kTwo, kTwo, kHalf, kOne));
  EXPECT_EQ(r.rt, Vec128::from_words(kTwo, kSmaxP, 0, 0));
  EXPECT_EQ(r.fpscr, Vec128::from_words(0, kOvf | kDiff, kUnf | kDiff, kDiff));
  // The same by MSB-0 bit number (references/fpscr.tsv): 61, 63, 94, 95, 127.
  for (unsigned bit = 0; bit < 128; ++bit)
    EXPECT_EQ(r.fpscr.bit(bit), bit == 61 || bit == 63 || bit == 94 || bit == 95 || bit == 127)
        << bit;
}

std::uint32_t boundary_single(Random& random) {
  const std::uint32_t exps[] = {0, 1, 2, 64, 126, 127, 128, 150, 253, 254, 255};
  const std::uint32_t fracs[] = {0, 1, 2, 0x400000, 0x7FFFFE, 0x7FFFFF};
  const auto x = random();
  const std::uint32_t e = (x & 3) != 0 ? exps[(x >> 8) % 11] : (x >> 8) & 0xFF;
  const std::uint32_t f = (x & 12) != 0 ? fracs[(x >> 16) % 6] : (x >> 16) & 0x7FFFFF;
  return static_cast<std::uint32_t>(((x >> 40) & 1) << 31) | (e << 23) | f;
}

TEST(SingleFuzz, ArithmeticMatchesTheExactModel) {
  Random random;
  for (int i = 0; i < 6000; ++i) {
    const std::uint32_t a = boundary_single(random), b = boundary_single(random);
    std::uint32_t c = boundary_single(random);
    // Often make the addend nearly cancel the product.
    if (i % 3 == 0)
      c = static_cast<std::uint32_t>(model_fma(a, b, 0, true, false).value) ^
          static_cast<std::uint32_t>(random() & 3);

    const auto check = [&](Sp got, Expected want, const char* name) {
      EXPECT_EQ(got.value, want.value) << name << std::hex << " " << a << " " << b << " " << c;
      EXPECT_EQ(got.flags, want.flags) << name << std::hex << " " << a << " " << b << " " << c;
    };
    check(rrr(i_fma, a, b, c), model_fma(a, b, c, false, false), "fma");
    check(rrr(i_fms, a, b, c), model_fma(a, b, c, false, true), "fms");
    check(rrr(i_fnms, a, b, c), model_fma(a, b, c, true, false), "fnms");
    check(rr(i_fa, a, b), model_fma(a, kOne, b, false, false), "fa");
    check(rr(i_fs, a, b), model_fma(a, kOne, b, false, true), "fs");
    check(rr(i_fm, a, b), model_fma(a, b, 0, false, false), "fm");
    if (::testing::Test::HasFailure()) break;
  }
}

TEST(Single, Compares) {
  const auto is = [](Opcode op, std::uint32_t a, std::uint32_t b) {
    const FpRun r = fp_step(enc::rr(op, kT, kA, kB), splat32(a), splat32(b));
    EXPECT_EQ(r.fpscr, Vec128{});  // compares set no flags (table 9-2)
    EXPECT_TRUE(r.rt == splat32(0) || r.rt == splat32(0xFFFFFFFF));
    return r.rt == splat32(0xFFFFFFFF);
  };
  EXPECT_TRUE(is(i_fceq, 0, kNegZero));
  EXPECT_TRUE(is(i_fceq, 0x007FFFFF, kNegZero));  // zeros whatever the fraction
  EXPECT_TRUE(is(i_fceq, kSmaxP, kSmaxP));        // no NaN
  EXPECT_FALSE(is(i_fceq, kOne, kNegOne));
  EXPECT_TRUE(is(i_fcmeq, kOne, kNegOne));
  EXPECT_FALSE(is(i_fcgt, 0, kNegZero));
  EXPECT_FALSE(is(i_fcgt, 0x007FFFFF, 0));
  EXPECT_TRUE(is(i_fcgt, kSmaxP, 0x7F800000));
  EXPECT_TRUE(is(i_fcgt, kNegOne, 0xC0000000));
  EXPECT_FALSE(is(i_fcgt, kSmaxN, kOne));
  EXPECT_TRUE(is(i_fcmgt, kSmaxN, kOne));
  EXPECT_FALSE(is(i_fcmgt, kNegZero, 0x007FFFFF));
}

// --- estimates ---------------------------------------------------------------

// The code sequences printed in the ISA, run on the simulator.
std::uint32_t reciprocal(std::uint32_t x) {
  const std::uint32_t y0 = rr(i_frest, x).value;
  const std::uint32_t y1 = rr(i_fi, x, y0).value;
  const std::uint32_t t1 = rrr(i_fnms, x, y1, kOne).value;
  return rrr(i_fma, t1, y1, y1).value;
}
std::uint32_t reciprocal_root(std::uint32_t x) {
  const std::uint32_t y0 = rr(i_frsqest, x).value;
  const std::uint32_t ax = x & 0x7FFFFFFF;
  const std::uint32_t y1 = rr(i_fi, ax, y0).value;
  std::uint32_t t1 = rr(i_fm, ax, y1).value;
  const std::uint32_t t2 = rr(i_fm, y1, kHalf).value;
  t1 = rrr(i_fnms, t1, y1, kOne).value;
  return rrr(i_fma, t1, t2, y1).value;
}

// Y is the largest value with x * Y < 1; y2 is Y or one below it (ISA p. 216).
TEST(Estimate, ReciprocalReachesTheIsaBound) {
  for (std::uint32_t f = 0; f < 0x800000; f += 509) {
    const std::uint32_t x = kOne | f;
    const std::uint64_t mx = 0x800000 | f;
    const auto y = static_cast<std::uint32_t>(((std::uint64_t{1} << 47) - 1) / mx);
    const std::uint32_t expected = 0x3F000000 | (y & 0x7FFFFF);
    const std::uint32_t got = reciprocal(x);
    ASSERT_TRUE(got == expected || got + 1 == expected) << std::hex << x << " " << got;
    ASSERT_EQ(reciprocal(x | kNegZero), got | kNegZero);
  }
}

// x * Y^2 < 1 and x * INC(Y)^2 >= 1; y2 is within one of Y (ISA p. 218).
TEST(Estimate, ReciprocalRootReachesTheIsaBound) {
  for (std::uint32_t x = kOne; x < 0x40800000; x += 1021) {  // [1, 4)
    const std::uint32_t got = reciprocal_root(x);
    const int ex = static_cast<int>(x >> 23);
    const auto below_one = [&](std::uint32_t y) {  // x * y^2 < 1
      __extension__ typedef unsigned __int128 u128;
      const u128 my = 0x800000 | (y & 0x7FFFFF);
      const int ey = static_cast<int>(y >> 23);
      const u128 product = u128{0x800000 | (x & 0x7FFFFF)} * my * my;
      return product < (u128{1} << (450 - ex - 2 * ey));
    };
    ASSERT_TRUE(below_one(got - 1)) << std::hex << x << " " << got;
    ASSERT_FALSE(below_one(got + 2)) << std::hex << x << " " << got;
  }
}

TEST(Estimate, ZeroGivesSmaxAndFlagsDivideByZero) {
  EXPECT_EQ(reciprocal(0), kSmaxP);       // "1/0 is defined to give 7FFF FFFF"
  EXPECT_EQ(reciprocal_root(0), kSmaxP);
  // ISA p. 217: denormal inputs split at fraction 0x000ff53c.
  for (std::uint32_t f = 0; f <= 0x7FFFFF; f += 997) {
    if (f <= 0x0FF53C)
      ASSERT_EQ(reciprocal_root(f), kSmaxP) << std::hex << f;
    else
      ASSERT_GE(reciprocal_root(f), 0x7FC00000u) << std::hex << f;
  }
  EXPECT_EQ(reciprocal_root(0x000FF53C), kSmaxP);

  // Per slot, bits 116..119.
  for (const Opcode op : {i_frest, i_frsqest}) {
    const FpRun r = fp_step(enc::rr(op, kT, kA), Vec128::from_words(kOne, 0, kTwo, 0x807FFFFF));
    EXPECT_EQ(r.fpscr, Vec128::from_words(0, 0, 0, 0x500));
    EXPECT_TRUE(r.fpscr.bit(117));
    EXPECT_TRUE(r.fpscr.bit(119));
  }
}

TEST(Estimate, LargeReciprocalsUnderflowToZero) {
  for (const std::uint32_t x : {0x7E800000u, 0x7F000000u, 0x7F800000u, kSmaxP, 0xFE800000u})
    EXPECT_EQ(reciprocal(x), 0u) << std::hex << x;
  EXPECT_NE(reciprocal(0x7E000000), 0u);  // 2^125
}

TEST(Estimate, InterpolateFollowsTheEquation) {
  EXPECT_EQ(rr(i_fi, 0x7FFFF, kOne).value, kOne);  // zero step
  // (1.5 - 1023 * 2^-13 * 524287 * 2^-19) = 5906105343 / 2^32
  EXPECT_EQ(rr(i_fi, 0x0007FFFF, 0x3F800000 | (0x1000u << 10) | 0x3FF).value, 0x3FB00401u);
  // Below 1.0 the result is renormalized: 1 - 1023 * 2^-14.
  EXPECT_EQ(rr(i_fi, 0x00040000, 0x3F8003FF).value, 0x3F700400u);
}

// --- conversions -------------------------------------------------------------

std::uint32_t convert(Opcode op, std::uint32_t a, int i8) {
  return fp_step(enc::ri8(op, kT, kA, i8), splat32(a)).rt.u32(0);
}

TEST(Convert, ToSignedSaturates) {
  EXPECT_EQ(convert(i_cflts, 0x3FC00000, 173), 1u);           // 1.5
  EXPECT_EQ(convert(i_cflts, 0xBFC00000, 173), 0xFFFFFFFFu);  // toward zero
  EXPECT_EQ(convert(i_cflts, 0x3FC00000, 172), 3u);           // times 2
  EXPECT_EQ(convert(i_cflts, 0x4EFFFFFF, 173), 0x7FFFFF80u);
  EXPECT_EQ(convert(i_cflts, 0x4F000000, 173), 0x7FFFFFFFu);  // 2^31
  EXPECT_EQ(convert(i_cflts, 0xCF000000, 173), 0x80000000u);
  EXPECT_EQ(convert(i_cflts, kSmaxP, 173), 0x7FFFFFFFu);
  EXPECT_EQ(convert(i_cflts, kSmaxN, 173), 0x80000000u);
  EXPECT_EQ(convert(i_cflts, 0x007FFFFF, 46), 0u);  // a denormal, whatever the scale
  EXPECT_EQ(convert(i_cflts, kNegZero, 173), 0u);
}

TEST(Convert, ToUnsignedSaturates) {
  EXPECT_EQ(convert(i_cfltu, kNegOne, 173), 0u);
  EXPECT_EQ(convert(i_cfltu, kSmaxN, 173), 0u);
  EXPECT_EQ(convert(i_cfltu, 0x4F000000, 173), 0x80000000u);
  EXPECT_EQ(convert(i_cfltu, 0x4F7FFFFF, 173), 0xFFFFFF00u);
  EXPECT_EQ(convert(i_cfltu, 0x4F800000, 173), 0xFFFFFFFFu);  // 2^32
  EXPECT_EQ(convert(i_cfltu, kSmaxP, 173), 0xFFFFFFFFu);
  EXPECT_EQ(fp_step(enc::ri8(i_cflts, kT, kA, 173), splat32(kSmaxP)).fpscr, Vec128{});
}

TEST(Convert, FromIntegerTruncatesAndScales) {
  EXPECT_EQ(convert(i_csflt, 1, 155), kOne);
  EXPECT_EQ(convert(i_csflt, 0xFFFFFFFF, 155), kNegOne);
  EXPECT_EQ(convert(i_csflt, 0x7FFFFFFF, 155), 0x4EFFFFFFu);
  EXPECT_EQ(convert(i_csflt, 0x80000000, 155), 0xCF000000u);
  EXPECT_EQ(convert(i_cuflt, 0x80000000, 155), 0x4F000000u);
  EXPECT_EQ(convert(i_cuflt, 0xFFFFFFFF, 155), 0x4F7FFFFFu);
  EXPECT_EQ(convert(i_csflt, 1, 154), kHalf);
  EXPECT_EQ(convert(i_csflt, 0, 28), 0u);
  const FpRun r = fp_step(enc::ri8(i_csflt, kT, kA, 28), splat32(1));  // 2^-127
  EXPECT_EQ(r.rt, Vec128{});
  EXPECT_EQ(r.fpscr, splat32(kUnf | kDiff));
}

TEST(Convert, WarnsInTheUnmodeledHardwareRange) {
  const auto warned = [](Opcode op, const Vec128& a, int i8) -> std::uint64_t {
    Harness h;
    h.spe.gpr[kA] = a;
    CycleEventStream stream;
    EventRecorder recorder;
    stream.add_observer(recorder);
    StepOptions options;
    options.events = &stream;
    h.step(enc::ri8(op, kT, kA, i8), kPc, options);
    for (const CycleEvent& e : recorder.events) {
      if (e.kind != EventKind::Warning) continue;
      EXPECT_EQ(e.args[0], static_cast<std::uint64_t>(WarningCode::ConvertUnmodeled));
      EXPECT_EQ(e.args[1], static_cast<std::uint64_t>(op));
      EXPECT_EQ(e.args[3], static_cast<std::uint64_t>(i8));
      return e.args[2];
    }
    return 0;
  };
  // sh = exponent + 23 - I8; slots with exponent 240, 241, 254, 255.
  const Vec128 v = Vec128::from_words(0x78000000, 0x78800000, 0x7F000000, kSmaxN);
  EXPECT_EQ(warned(i_cflts, v, 0), 0xEu);  // bit k = slot k
  EXPECT_EQ(warned(i_cfltu, v, 14), 0x8u);
  EXPECT_EQ(warned(i_cflts, v, 15), 0u);
  EXPECT_EQ(warned(i_cfltu, v, 173), 0u);
}

}  // namespace
}  // namespace spu::test
