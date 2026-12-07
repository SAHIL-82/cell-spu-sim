// frest, frsqest and fi. The estimate tables are from RPCS3 (ref:
// references/*_lut.tsv); the interpolation is the ISA's equation.
#include <array>

#include "softfloat.hpp"

namespace spu::sf {
namespace {

constexpr std::array<std::uint32_t, 32> kFrestFraction{
#define SPU_LUT_FREST_FRACTION
#include "spu/estimate_tables.inc"
#undef SPU_LUT_FREST_FRACTION
};
constexpr std::array<std::uint32_t, 256> kFrestExponent{
#define SPU_LUT_FREST_EXPONENT
#include "spu/estimate_tables.inc"
#undef SPU_LUT_FREST_EXPONENT
};
constexpr std::array<std::uint32_t, 64> kFrsqestFraction{
#define SPU_LUT_FRSQEST_FRACTION
#include "spu/estimate_tables.inc"
#undef SPU_LUT_FRSQEST_FRACTION
};
constexpr std::array<std::uint32_t, 256> kFrsqestExponent{
#define SPU_LUT_FRSQEST_EXPONENT
#include "spu/estimate_tables.inc"
#undef SPU_LUT_FRSQEST_EXPONENT
};

}  // namespace

std::uint32_t sp_frest(std::uint32_t a) {
  return (a & 0x80000000u) | kFrestExponent[(a >> 23) & 0xFF] | kFrestFraction[(a >> 18) & 0x1F];
}

std::uint32_t sp_frsqest(std::uint32_t a) {
  return kFrsqestExponent[(a >> 23) & 0xFF] | kFrsqestFraction[(a >> 18) & 0x3F];
}

// (-1)^S * (1.BaseFraction - 0.000StepFraction * Y) * 2^(E - 127), truncated.
// B holds S, E, a 13-bit base and a 10-bit step; Y is A's low 19 bits.
Result32 sp_interpolate(std::uint32_t a, std::uint32_t b) {
  const std::uint64_t base = (b >> 10) & 0x1FFF;
  const std::uint64_t step = b & 0x3FF;
  const std::uint64_t y = a & 0x7FFFF;
  // In units of 2^-32; always positive.
  const std::uint64_t m = ((0x2000 | base) << 19) - step * y;
  const int exponent = static_cast<int>((b >> 23) & 0xFF) - 127 - 32;
  Result32 r = sp_pack({(b >> 31) != 0, exponent, m});
  r.flags |= sp_input_diff(a) | sp_input_diff(b);
  return r;
}

}  // namespace spu::sf
