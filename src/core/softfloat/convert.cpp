// Scaled conversions between integers and extended-range single precision. The
// ISA leaves scales outside 0..127 undefined; assumed: the same arithmetic.
#include "softfloat.hpp"

namespace spu::sf {

// trunc(a * 2^scale), saturated.
std::uint32_t sp_to_int(std::uint32_t a, int scale, bool is_signed) {
  if (sp_is_zero(a)) return 0;
  const bool negative = (a >> 31) != 0;
  const std::uint64_t mantissa = (a & 0x007FFFFF) | 0x00800000;
  const int shift = static_cast<int>((a >> 23) & 0xFF) - 150 + scale;

  std::uint64_t magnitude = 0;
  if (shift >= 9)
    magnitude = std::uint64_t{1} << 32;  // at least 2^32: saturates
  else if (shift >= 0)
    magnitude = mantissa << shift;
  else if (shift > -24)
    magnitude = mantissa >> -shift;

  if (!is_signed) {
    if (negative) return 0;
    return magnitude > 0xFFFFFFFFu ? 0xFFFFFFFFu : static_cast<std::uint32_t>(magnitude);
  }
  const std::uint64_t limit = negative ? 0x80000000u : 0x7FFFFFFFu;
  const auto clamped = static_cast<std::uint32_t>(magnitude > limit ? limit : magnitude);
  return negative ? 0u - clamped : clamped;
}

// a / 2^scale, truncated.
Result32 int_to_sp(std::uint32_t a, int scale, bool is_signed) {
  const bool negative = is_signed && (a >> 31) != 0;
  const std::uint32_t magnitude = negative ? 0u - a : a;
  return sp_pack({negative, -scale, magnitude});
}

}  // namespace spu::sf
