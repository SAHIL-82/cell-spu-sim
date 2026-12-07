// Behavioural check of the frest/frsqest tables, whose only source is RPCS3.
// SPU ISA v1.2 pp.215-219 give the result format, the fi equation, the
// Newton-Raphson sequences and a 1 ulp error bound. We run those sequences in
// exact integer arithmetic over every mantissa and require the bound.
#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <utility>

#include "tsv.hpp"

namespace {

__extension__ typedef __int128 i128;

// value = m * 2^e, exact
struct Num {
  i128 m;
  int e;
};

Num from_bits(std::uint32_t x) {
  const std::uint32_t exp = (x >> 23) & 0xFF;
  if (exp == 0) return {0, 0};
  const i128 mag = (x & 0x7FFFFF) | 0x800000;
  return {(x >> 31) ? -mag : mag, static_cast<int>(exp) - 150};
}

// Truncate toward zero to a 24-bit significand (no range handling: the sweeps
// below stay far from the format limits).
std::uint32_t to_bits(Num v) {
  if (v.m == 0) return 0;
  const std::uint32_t sign = v.m < 0 ? 0x80000000u : 0u;
  i128 mag = v.m < 0 ? -v.m : v.m;
  int e = v.e;
  while (mag >= (i128{1} << 24)) {
    mag >>= 1;
    ++e;
  }
  while (mag < (i128{1} << 23)) {
    mag <<= 1;
    --e;
  }
  return sign | (static_cast<std::uint32_t>(e + 150) << 23) |
         (static_cast<std::uint32_t>(mag) & 0x7FFFFF);
}

Num mul(Num a, Num b) { return {a.m * b.m, a.e + b.e}; }

Num add(Num a, Num b) {
  if (a.m == 0) return b;
  if (b.m == 0) return a;
  if (a.e < b.e) std::swap(a, b);
  return {a.m * (i128{1} << (a.e - b.e)) + b.m, b.e};
}

Num neg(Num a) { return {-a.m, a.e}; }

std::uint32_t fm(std::uint32_t a, std::uint32_t b) {
  return to_bits(mul(from_bits(a), from_bits(b)));
}
std::uint32_t fma(std::uint32_t a, std::uint32_t b, std::uint32_t c) {
  return to_bits(add(mul(from_bits(a), from_bits(b)), from_bits(c)));
}
std::uint32_t fnms(std::uint32_t a, std::uint32_t b, std::uint32_t c) {
  return to_bits(add(from_bits(c), neg(mul(from_bits(a), from_bits(b)))));
}

// ISA p.219: (-1)^S * (1.BaseFraction - 0.000StepFraction * Y) * 2^(E-127)
std::uint32_t fi(std::uint32_t a, std::uint32_t est) {
  const std::int64_t base = std::int64_t{0x2000 | ((est >> 10) & 0x1FFF)} << 19;
  const std::int64_t step = std::int64_t{est & 0x3FF} * (a & 0x7FFFF);
  i128 m = base - step;  // units of 2^-32
  if (est >> 31) m = -m;
  return to_bits({m, static_cast<int>((est >> 23) & 0xFF) - 127 - 32});
}

struct Lut {
  std::array<std::uint32_t, 64> fraction{};
  std::array<std::uint32_t, 256> exponent{};
};

Lut load(const char* name) {
  Lut lut;
  for (const auto& r : spu::test::read_tsv(std::string(name) + "_fraction_lut.tsv"))
    lut.fraction.at(spu::test::num(r.at("index"))) = spu::test::num(r.at("value"));
  for (const auto& r : spu::test::read_tsv(std::string(name) + "_exponent_lut.tsv"))
    lut.exponent.at(spu::test::num(r.at("index"))) = spu::test::num(r.at("value"));
  return lut;
}

constexpr std::uint32_t kOne = 0x3F800000;
constexpr std::uint32_t kHalf = 0x3F000000;

struct Sweep {
  std::uint32_t failures = 0;
  std::uint32_t first_bad_input = 0;
  void record(std::uint32_t x, std::uint32_t got, std::uint32_t want) {
    if (std::llabs(std::int64_t{got} - std::int64_t{want}) > 1 && failures++ == 0)
      first_bad_input = x;
  }
};

}  // namespace

TEST(EstimateLut, FrestSequenceIsWithinOneUlpForEveryMantissa) {
  const Lut lut = load("frest");
  Sweep sweep;
  for (std::uint32_t frac = 0; frac < (1u << 23); ++frac) {
    const std::uint32_t x = kOne | frac;
    const std::uint32_t y0 = lut.fraction[(x >> 18) & 0x1F] | lut.exponent[(x >> 23) & 0xFF];
    const std::uint32_t y1 = fi(x, y0);
    const std::uint32_t y2 = fma(fnms(x, y1, kOne), y1, y1);
    // ISA p.216: Y is the largest value with x*Y < 1; here Y is in [0.5, 1).
    const std::uint64_t my = ((std::uint64_t{1} << 47) - 1) / (0x800000u | frac);
    const std::uint32_t want = kHalf | (static_cast<std::uint32_t>(my) & 0x7FFFFF);
    sweep.record(x, y2, want);
  }
  EXPECT_EQ(sweep.failures, 0u) << "first bad input 0x" << std::hex << sweep.first_bad_input;
}

TEST(EstimateLut, FrsqestSequenceIsWithinOneUlpForEveryMantissa) {
  const Lut lut = load("frsqest");
  Sweep sweep;
  for (std::uint32_t ex = 0; ex < 2; ++ex) {  // both exponent parities: [1,4)
    std::uint64_t my = (1u << 24) - 1;        // largest Y; decreases as x grows
    for (std::uint32_t frac = 0; frac < (1u << 23); ++frac) {
      const std::uint32_t x = (kOne + (ex << 23)) | frac;
      const std::uint32_t y0 = lut.fraction[(x >> 18) & 0x3F] | lut.exponent[(x >> 23) & 0xFF];
      const std::uint32_t y1 = fi(x, y0);
      const std::uint32_t t1 = fm(x, y1);
      const std::uint32_t t2 = fm(y1, kHalf);
      const std::uint32_t y2 = fma(fnms(t1, y1, kOne), t2, y1);
      // ISA p.218: Y is the largest value with x*Y^2 < 1; Y = my * 2^-24.
      const i128 mx = 0x800000 | frac;
      const i128 limit = i128{1} << (71 - ex);
      while (mx * static_cast<i128>(my) * static_cast<i128>(my) >= limit) --my;
      const std::uint32_t want = kHalf | (static_cast<std::uint32_t>(my) & 0x7FFFFF);
      sweep.record(x, y2, want);
    }
  }
  EXPECT_EQ(sweep.failures, 0u) << "first bad input 0x" << std::hex << sweep.first_bad_input;
}

// The sweeps above touch three exponents. Check every other entry against the
// exponent the result must have: 1/x for x in (2^k, 2^(k+1)) lies in 2^(-k-1).
TEST(EstimateLut, FrestExponentTableMatchesReciprocalExponent) {
  const Lut lut = load("frest");
  EXPECT_EQ(lut.exponent[0], 0x7F800000u);  // zero input: saturates
  for (std::uint32_t e = 1; e < 256; ++e) {
    // ISA p.216: |x| >= 2^126 (e >= 253) underflows to zero.
    const std::uint32_t want = e < 253 ? (253 - e) << 23 : 0u;
    EXPECT_EQ(lut.exponent[e], want) << "input exponent " << e;
  }
}

TEST(EstimateLut, FrsqestExponentTableMatchesRootExponent) {
  const Lut lut = load("frsqest");
  EXPECT_EQ(lut.exponent[0], 0x7F800000u);
  for (int e = 1; e < 256; ++e) {
    // floor((e - 127) / 2) without relying on signed shifts
    const int half = (e - 127 + 128) / 2 - 64;
    EXPECT_EQ(lut.exponent[static_cast<std::size_t>(e)],
              static_cast<std::uint32_t>(126 - half) << 23)
        << "input exponent " << e;
  }
}
