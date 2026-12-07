// Double precision, the FPSCR and profile gating (SPU ISA v1.2 section 9.2,
// with the SPE choices described in src/core/softfloat/f64.cpp).
#include <gtest/gtest.h>

#include <bit>
#include <cmath>
#include <limits>
#include <cstdint>

#include "spu/encoder.hpp"
#include "support/exact_model.hpp"
#include "support/float_harness.hpp"

namespace spu::test {
namespace {

using enum Opcode;

constexpr std::uint64_t kOne = 0x3FF0000000000000, kNegOne = 0xBFF0000000000000;
constexpr std::uint64_t kTwo = 0x4000000000000000, kHalf = 0x3FE0000000000000;
constexpr std::uint64_t kInf = 0x7FF0000000000000, kNegInf = 0xFFF0000000000000;
constexpr std::uint64_t kQnan = 0x7FF8000000000000, kPayload = 0xFFF8000000001234;
constexpr std::uint64_t kSnan = 0x7FF0000000000001, kMax = 0x7FEFFFFFFFFFFFFF;
constexpr std::uint64_t kMinNormal = 0x0010000000000000, kDenorm = 0x000FFFFFFFFFFFFF;
constexpr std::uint64_t kSign = 0x8000000000000000, kUlpHalf = 0x3CA0000000000000;  // 2^-53
constexpr std::uint32_t kOvf = 0x2000, kUnf = 0x1000, kInx = 0x800, kInv = 0x400, kNan = 0x200,
                        kDen = 0x100;
enum : unsigned { kNearest, kZero, kUp, kDown };

// RN0 is bits 20:21, RN1 bits 22:23.
Vec128 modes(unsigned rn0, unsigned rn1) {
  return Vec128::from_words((rn0 << 10) | (rn1 << 8), 0, 0, 0);
}

struct Dp {
  std::uint64_t value;
  std::uint32_t flags;  // slice 0
};
Dp dp(Opcode op, std::uint64_t a, std::uint64_t b = 0, std::uint64_t t = 0,
      unsigned mode = kNearest) {
  const FpRun r = fp_step(enc::rr(op, kT, kA, kB), splat64(a), splat64(b), {}, splat64(t),
                          modes(mode, mode));
  EXPECT_EQ(r.result, StepResult::Ok);
  return {r.rt.u64(0), r.fpscr.u32(1)};
}
#define EXPECT_DP(expr, v, f)  \
  do {                         \
    const Dp got = (expr);     \
    EXPECT_EQ(got.value, (v)); \
    EXPECT_EQ(got.flags, (f)); \
  } while (false)

TEST(Double, EachSliceUsesItsOwnRoundingMode) {
  // 1 + 2^-53 is a tie; -1 - 2^-53 its mirror.
  const std::uint64_t up1 = kOne + 1;
  const std::uint64_t plus[] = {kOne, kOne, up1, kOne};
  const std::uint64_t minus[] = {kNegOne, kNegOne, kNegOne, up1 | kSign};
  for (unsigned rn0 = 0; rn0 < 4; ++rn0) {
    for (unsigned rn1 = 0; rn1 < 4; ++rn1) {
      const FpRun r = fp_step(enc::rr(i_dfa, kT, kA, kB), pair64(kOne, kNegOne),
                              pair64(kUlpHalf, kUlpHalf | kSign), {}, {}, modes(rn0, rn1));
      EXPECT_EQ(r.rt.u64(0), plus[rn0]) << rn0 << rn1;
      EXPECT_EQ(r.rt.u64(1), minus[rn1]) << rn0 << rn1;
      EXPECT_EQ(r.fpscr.u32(1), kInx);
      EXPECT_EQ(r.fpscr.u32(2), kInx);
      EXPECT_EQ(r.fpscr.u32(0), modes(rn0, rn1).u32(0));  // control bits kept
    }
  }
}

TEST(Double, OverflowFollowsTheRoundingMode) {
  const std::uint64_t want[] = {kInf, kMax, kInf, kMax};
  const std::uint64_t negative[] = {kNegInf, kMax | kSign, kMax | kSign, kNegInf};
  for (unsigned m = 0; m < 4; ++m) {
    EXPECT_DP(dp(i_dfm, kMax, kTwo, 0, m), want[m], kOvf | kInx);
    EXPECT_DP(dp(i_dfm, kMax | kSign, kTwo, 0, m), negative[m], kOvf | kInx);
  }
}

TEST(Double, DenormalResultsAreIeeeButDenormalOperandsAreZero) {
  EXPECT_DP(dp(i_dfm, kMinNormal, kHalf), 0x0008000000000000u, 0u);  // exact: no UNF
  EXPECT_DP(dp(i_dfm, kMinNormal + 1, kHalf), 0x0008000000000000u, kUnf | kInx);
  EXPECT_DP(dp(i_dfm, kMinNormal + 1, kHalf, 0, kUp), 0x0008000000000001u, kUnf | kInx);
  EXPECT_DP(dp(i_dfa, kDenorm, kOne), kOne, kDen);
  EXPECT_DP(dp(i_dfa, kDenorm | kSign, kSign), kSign, kDen);  // the sign is kept
  EXPECT_DP(dp(i_dfm, kDenorm, kTwo), 0u, kDen);
  EXPECT_DP(dp(i_dfm, kDenorm, kInf), kQnan, kDen | kInv);
}

TEST(Double, NanResultsAreTheDefaultNan) {
  EXPECT_DP(dp(i_dfa, kPayload, kOne), kQnan, kNan);
  EXPECT_DP(dp(i_dfs, kOne, kPayload), kQnan, kNan);
  EXPECT_DP(dp(i_dfm, kSnan, kOne), kQnan, kNan | kInv);
  EXPECT_DP(dp(i_dfma, kOne, kOne, kSnan), kQnan, kNan | kInv);
  EXPECT_DP(dp(i_dfnma, kPayload, kOne, kOne), kQnan, kNan);  // sign not negated
  EXPECT_DP(dp(i_dfnms, kOne, kOne, kPayload), kQnan, kNan);
}

TEST(Double, InfinitiesAndInvalidOperations) {
  EXPECT_DP(dp(i_dfa, kInf, kOne), kInf, 0u);
  EXPECT_DP(dp(i_dfs, kOne, kInf), kNegInf, 0u);
  EXPECT_DP(dp(i_dfs, kInf, kInf), kQnan, kInv);
  EXPECT_DP(dp(i_dfm, 0, kNegInf), kQnan, kInv);
  EXPECT_DP(dp(i_dfma, kInf, kOne, kNegInf), kQnan, kInv);
  EXPECT_DP(dp(i_dfma, kInf, 0, kQnan), kQnan, kInv | kNan);
  EXPECT_DP(dp(i_dfnma, kInf, kOne, kOne), kNegInf, 0u);
}

TEST(Double, ZeroSigns) {
  EXPECT_DP(dp(i_dfa, 0, kSign), 0u, 0u);
  EXPECT_DP(dp(i_dfa, 0, kSign, 0, kDown), kSign, 0u);
  EXPECT_DP(dp(i_dfa, kSign, kSign), kSign, 0u);
  EXPECT_DP(dp(i_dfs, kOne, kOne), 0u, 0u);
  EXPECT_DP(dp(i_dfs, kOne, kOne, 0, kDown), kSign, 0u);
  EXPECT_DP(dp(i_dfm, kNegOne, 0), kSign, 0u);
}

TEST(Double, FusedFormsRoundOnce) {
  const std::uint64_t a = kOne + 1;                  // 1 + 2^-52
  const std::uint64_t t = (kOne + 2) | kSign;        // -(1 + 2^-51)
  EXPECT_DP(dp(i_dfma, a, a, t), 0x3970000000000000u, 0u);  // 2^-104
  EXPECT_DP(dp(i_dfms, a, a, t ^ kSign), 0x3970000000000000u, 0u);
  EXPECT_DP(dp(i_dfnma, a, a, t), 0xB970000000000000u, 0u);
  EXPECT_DP(dp(i_dfnms, a, a, t ^ kSign), 0xB970000000000000u, 0u);
  // The negation follows rounding: 1*1 - 1 = +0, negated to -0.
  EXPECT_DP(dp(i_dfnms, kOne, kOne, kOne), kSign, 0u);
  // Directed rounding is applied before the negation.
  EXPECT_DP(dp(i_dfnma, kOne, kOne, kUlpHalf, kUp), (kOne + 1) | kSign, kInx);
}

std::uint64_t boundary_double(Random& random) {
  const std::uint64_t exps[] = {0, 1, 2, 54, 511, 969, 1022, 1023, 1024, 1076, 1536, 2045, 2046};
  const std::uint64_t fracs[] = {0, 1, 2, 0x8000000000000, 0xFFFFFFFFFFFFE, 0xFFFFFFFFFFFFF};
  const auto x = random();
  const std::uint64_t e = (x & 3) != 0 ? exps[(x >> 8) % 13] : (x >> 8) % 2047;
  const std::uint64_t f = (x & 12) != 0 ? fracs[(x >> 24) % 6] : random() >> 12;
  const std::uint64_t v = ((x >> 40) & 1) << 63 | e << 52 | f;
  return e == 0 ? v & kSign : v;  // finite, and no denormal operands
}

TEST(DoubleFuzz, FiniteArithmeticMatchesTheExactModel) {
  Random random;
  for (int i = 0; i < 1500; ++i) {
    const std::uint64_t a = boundary_double(random), b = boundary_double(random);
    std::uint64_t c = boundary_double(random);
    const unsigned mode = static_cast<unsigned>(random() % 4);
    if (i % 3 == 0) {  // nearly cancel the product
      const std::uint64_t p = model_dfma(a, b, 0, kNearest).value ^ kSign;
      if ((p & ~kSign) < kInf && (p & kInf) != 0) c = p ^ (random() & 3);
    }
    const auto check = [&](Dp got, Expected want, const char* name) {
      EXPECT_EQ(got.value, want.value)
          << name << std::hex << " " << a << " " << b << " " << c << " " << mode;
      EXPECT_EQ(got.flags, want.flags)
          << name << std::hex << " " << a << " " << b << " " << c << " " << mode;
    };
    check(dp(i_dfma, a, b, c, mode), model_dfma(a, b, c, mode), "dfma");
    check(dp(i_dfms, a, b, c ^ kSign, mode), model_dfma(a, b, c, mode), "dfms");
    check(dp(i_dfa, a, c, 0, mode), model_dfma(a, kOne, c, mode), "dfa");
    check(dp(i_dfs, a, c ^ kSign, 0, mode), model_dfma(a, kOne, c, mode), "dfs");
    // -0 as the addend leaves the sign of a zero product, except toward -inf.
    const std::uint64_t zero = mode == kDown ? 0 : kSign;
    check(dp(i_dfm, a, b, 0, mode), model_dfma(a, b, zero, mode), "dfm");
    if (::testing::Test::HasFailure()) break;
  }
}

// A second oracle: the host's IEEE unit in its default rounding mode, on
// operands and results where the SPE choices do not apply.
TEST(DoubleFuzz, NearestMatchesTheHostForNormalValues) {
  static_assert(std::numeric_limits<double>::is_iec559);
  Random random;
  const auto operand = [&] {
    const std::uint64_t x = random();
    return (x & 0x800FFFFFFFFFFFFF) | ((900 + random() % 250) << 52);
  };
  const auto bits = [](double d) { return std::bit_cast<std::uint64_t>(d); };
  for (int i = 0; i < 5000; ++i) {
    const std::uint64_t a = operand(), b = operand(), c = operand();
    const double x = std::bit_cast<double>(a), y = std::bit_cast<double>(b),
                 z = std::bit_cast<double>(c);
    ASSERT_EQ(dp(i_dfa, a, b).value, bits(x + y));
    ASSERT_EQ(dp(i_dfm, a, b).value, bits(x * y));
    ASSERT_EQ(dp(i_dfma, a, b, c).value, bits(std::fma(x, y, z)));
  }
}

TEST(Conversions, ExtendSingleToDouble) {
  const auto fesd = [](std::uint32_t a) {
    // The right word of each doubleword is ignored.
    const FpRun r = fp_step(enc::rr(i_fesd, kT, kA), Vec128::from_words(a, 0xFFFFFFFF, a, 7));
    EXPECT_EQ(r.rt.u64(0), r.rt.u64(1));
    EXPECT_EQ(r.fpscr.u32(1), r.fpscr.u32(2));
    return Dp{r.rt.u64(0), r.fpscr.u32(1)};
  };
  EXPECT_DP(fesd(0x3F800000), kOne, 0u);
  EXPECT_DP(fesd(0x7F7FFFFF), 0x47EFFFFFE0000000u, 0u);
  EXPECT_DP(fesd(0x80000000), kSign, 0u);
  EXPECT_DP(fesd(0x7F800000), kInf, 0u);  // IEEE here, not extended range
  EXPECT_DP(fesd(0x7FC01234), kQnan, kNan);
  EXPECT_DP(fesd(0x7F800001), kQnan, kNan | kInv);
  EXPECT_DP(fesd(0x807FFFFF), kSign, kDen);
}

TEST(Conversions, RoundDoubleToSingle) {
  const auto frds = [](std::uint64_t a, unsigned mode) {
    const FpRun r = fp_step(enc::rr(i_frds, kT, kA), splat64(a), {}, {}, splat32(0xFFFFFFFF),
                            modes(mode, mode));
    EXPECT_EQ(r.rt.u32(1), 0u);  // zeros in the right word
    EXPECT_EQ(r.rt.u32(3), 0u);
    return Dp{r.rt.u32(0), r.fpscr.u32(1)};
  };
  EXPECT_DP(frds(kOne + 1, kNearest), 0x3F800000u, kInx);
  EXPECT_DP(frds(kOne + 1, kUp), 0x3F800001u, kInx);
  EXPECT_DP(frds(0x47F0000000000000, kNearest), 0x7F800000u, kOvf | kInx);  // 2^128
  EXPECT_DP(frds(0x47F0000000000000, kZero), 0x7F7FFFFFu, kOvf | kInx);
  EXPECT_DP(frds(0x37D0000000000000, kNearest), 0x00080000u, 0u);  // 2^-130
  EXPECT_DP(frds(1, kUp), 0u, kDen);  // a denormal double is zero
  EXPECT_DP(frds(0x3690000000000000, kUp), 1u, kUnf | kInx);  // 2^-150
  EXPECT_DP(frds(kPayload, kNearest), 0x7FC00000u, kNan);
  EXPECT_DP(frds(kNegInf, kNearest), 0xFF800000u, 0u);
}

constexpr Opcode kEdpOnly[] = {i_dfceq, i_dfcmeq, i_dfcgt, i_dfcmgt, i_dftsv};

TEST(Profiles, DoubleComparesAreInvalidOnCell) {
  for (const Opcode op : kEdpOnly) {
    Harness h;
    h.spe.gpr[kT] = splat32(7);
    h.spe.gpr[kA] = splat64(kSnan);
    EXPECT_EQ(h.step(enc::rr(op, kT, kA, kA)), StepResult::Stopped);  // default: cell
    EXPECT_EQ(h.spe.status, 0x20u);
    EXPECT_EQ(h.spe.pc, kPc);
    EXPECT_EQ(h.spe.gpr[kT], splat32(7));
    EXPECT_EQ(h.spe.fpscr, Fpscr{});

    EXPECT_EQ(fp_step(enc::rr(op, kT, kA, kB), {}).result, StepResult::Ok);  // celledp
  }
  // The other double instructions run on both.
  for (const Opcode op : {i_dfa, i_dfm, i_dfnma, i_fesd, i_frds})
    EXPECT_EQ(fp_step(enc::rr(op, kT, kA, kB), {}, {}, {}, {}, {}, Profile::Cell).result,
              StepResult::Ok);
}

TEST(Profiles, DoubleCompares) {
  const auto is = [](Opcode op, std::uint64_t a, std::uint64_t b, std::uint32_t flags = 0) {
    const Dp r = dp(op, a, b);
    EXPECT_EQ(r.flags, flags);
    EXPECT_TRUE(r.value == 0 || r.value == ~std::uint64_t{0});
    return r.value != 0;
  };
  EXPECT_TRUE(is(i_dfceq, 0, kSign));
  EXPECT_TRUE(is(i_dfceq, kInf, kInf));
  EXPECT_FALSE(is(i_dfceq, kQnan, kQnan, kInv));
  EXPECT_TRUE(is(i_dfcmeq, kOne, kNegOne));
  EXPECT_FALSE(is(i_dfcgt, 0, kSign));
  EXPECT_TRUE(is(i_dfcgt, kNegOne, kNegInf));
  EXPECT_FALSE(is(i_dfcgt, kInf, kPayload, kInv));
  EXPECT_TRUE(is(i_dfcmgt, kNegInf, kMax));
  EXPECT_TRUE(is(i_dfceq, kDenorm, 0, kDen));  // assumed: flushed like arithmetic
}

TEST(Profiles, TestSpecialValue) {
  // I7 bits, most significant first (ISA p. 230).
  const std::uint64_t value[] = {kPayload, kInf, kNegInf, 0, kSign, 1, kDenorm | kSign};
  for (unsigned category = 0; category < 7; ++category) {
    for (unsigned bit = 0; bit < 7; ++bit) {
      const FpRun r = fp_step(enc::ri7(i_dftsv, kT, kA, static_cast<int>(0x40u >> bit)),
                              pair64(value[category], kOne));
      EXPECT_EQ(r.rt, pair64(category == bit ? ~std::uint64_t{0} : 0, 0)) << category << bit;
      EXPECT_EQ(r.fpscr, Vec128{});
    }
  }
}

// --- FPSCR -------------------------------------------------------------------

const Vec128 kImplemented = Vec128::from_words(0x00000F07, 0x00003F07, 0x00003F07, 0x00000F07);

TEST(Fpscr, WriteAndReadMaskUnusedBits) {
  Harness h;
  h.spe.gpr[1] = splat32(0xFFFFFFFF);
  h.spe.gpr[2] = splat32(0x5A5A5A5A);
  h.step(enc::rr(i_fscrwr, 2, 1));
  EXPECT_EQ(h.spe.gpr[2], splat32(0x5A5A5A5A));  // RT is a false target
  h.step(enc::rr(i_fscrrd, 3));
  EXPECT_EQ(h.spe.gpr[3], kImplemented);
  h.spe.gpr[1] = {};
  h.step(enc::rr(i_fscrwr, 0, 1));
  EXPECT_EQ(h.spe.fpscr.value(), Vec128{});
}

TEST(Fpscr, FlagsAreStickyUntilWritten) {
  Harness h;
  CycleEventStream stream;
  EventRecorder recorder;
  stream.add_observer(recorder);
  StepOptions options;
  options.events = &stream;

  h.spe.gpr[1] = splat32(0x7FFFFFFF);  // fa overflows every slot
  h.step(enc::rr(i_fa, 2, 1, 1), kPc, options);
  const Vec128 flags = splat32(5);
  EXPECT_EQ(h.spe.fpscr.value(), flags);
  h.step(enc::rr(i_fa, 2, 4, 4), kPc, options);  // clean: nothing clears
  EXPECT_EQ(h.spe.fpscr.value(), flags);

  h.spe.gpr[5] = splat64(kDenorm);  // double flags join them
  h.step(enc::rr(i_dfa, 6, 5, 4), kPc, options);
  EXPECT_EQ(h.spe.fpscr.value(), Vec128::from_words(5, 0x105, 0x105, 5));
  EXPECT_TRUE(h.spe.fpscr.value().bit(55));
  EXPECT_TRUE(h.spe.fpscr.value().bit(87));

  unsigned changes = 0;
  for (const CycleEvent& e : recorder.events) changes += e.kind == EventKind::FpscrChange;
  EXPECT_EQ(changes, 2u);  // only when a bit changes
}

}  // namespace
}  // namespace spu::test
