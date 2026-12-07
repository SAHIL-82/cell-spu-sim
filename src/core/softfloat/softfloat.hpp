#pragma once

#include <bit>
#include <cstdint>

#include "spu/types.hpp"

// Integer-only floating point (spec: SPU ISA v1.2 chapter 9). Every function is
// pure and returns its exception flags beside the value.
namespace spu::sf {

__extension__ typedef unsigned __int128 u128;

// --- FPSCR layout (ref: fpscr.tsv) -------------------------------------------

// Single precision, slot k: word k.
inline constexpr std::uint32_t kSpOvf = 4, kSpUnf = 2, kSpDiff = 1;
// Divide-by-zero, slot k: word 3, kSpDbz0 >> k.
inline constexpr std::uint32_t kSpDbz0 = 0x800;
// Double precision: slice 0 in word 1, slice 1 in word 2.
inline constexpr std::uint32_t kDpOvf = 0x2000, kDpUnf = 0x1000, kDpInx = 0x800, kDpInv = 0x400,
                               kDpNan = 0x200, kDpDenorm = 0x100;

// RN0 and RN1 encodings.
enum class Round : std::uint8_t { Nearest = 0, Zero = 1, Up = 2, Down = 3 };

inline Round rounding_mode(const Vec128& fpscr, unsigned slice) {
  return static_cast<Round>((fpscr.u32(0) >> (10 - 2 * slice)) & 3u);
}

// --- exact intermediate values -------------------------------------------------

// (-1)^sign * sig * 2^exp. sig == 0 is a zero.
struct Exact {
  bool sign = false;
  int exp = 0;
  u128 sig = 0;
};

inline int msb(u128 v) {  // v != 0
  const auto high = static_cast<std::uint64_t>(v >> 64);
  if (high != 0) return 127 - std::countl_zero(high);
  return 63 - std::countl_zero(static_cast<std::uint64_t>(v));
}

// Right shift that ORs every bit shifted out into bit 0.
inline u128 shift_right_jam(u128 v, int n) {
  if (n <= 0) return v;
  if (n >= 128) return v != 0 ? 1 : 0;
  const u128 lost = v & ((u128{1} << n) - 1);
  return (v >> n) | (lost != 0 ? 1 : 0);
}

// Sum of two nonzero values whose significands have at most 106 bits. The result
// is exact, or has a sticky bit far below any precision it will be rounded to.
// A zero sum has sig == 0; the caller chooses its sign.
inline Exact add(Exact a, Exact b) {
  const auto align = [](Exact& v) {
    const int up = 125 - msb(v.sig);
    v.sig <<= up;
    v.exp -= up;
  };
  align(a);
  align(b);
  if (b.exp > a.exp || (b.exp == a.exp && b.sig > a.sig)) {
    const Exact t = a;
    a = b;
    b = t;
  }
  const u128 small = shift_right_jam(b.sig, a.exp - b.exp);
  a.sig = a.sign == b.sign ? a.sig + small : a.sig - small;
  return a;
}

// --- extended-range single precision (f32_ext.cpp) ---------------------------

inline constexpr std::uint32_t kSmax = 0x7FFFFFFF;  // spec

struct Result32 {
  std::uint32_t value = 0;
  std::uint32_t flags = 0;  // kSp*
};

inline bool sp_is_zero(std::uint32_t v) { return (v & 0x7F800000u) == 0; }
inline bool sp_is_denorm(std::uint32_t v) { return sp_is_zero(v) && (v & 0x007FFFFFu) != 0; }
inline bool sp_is_max_exp(std::uint32_t v) { return (v & 0x7F800000u) == 0x7F800000u; }
// DIFF as caused by an operand.
inline std::uint32_t sp_input_diff(std::uint32_t v) {
  return sp_is_max_exp(v) || sp_is_denorm(v) ? kSpDiff : 0;
}

// Truncates an exact value to the extended-range format.
Result32 sp_pack(const Exact& v);
// a * b + c, with the product or the addend negated. fa and fs are b = 1.0.
Result32 sp_madd(std::uint32_t a, std::uint32_t b, std::uint32_t c, bool negate_product,
                 bool negate_addend);
Result32 sp_add(std::uint32_t a, std::uint32_t b, bool subtract);
Result32 sp_mul(std::uint32_t a, std::uint32_t b);
bool sp_equal(std::uint32_t a, std::uint32_t b, bool magnitude);
bool sp_greater(std::uint32_t a, std::uint32_t b, bool magnitude);

// --- estimates (estimate.cpp) ------------------------------------------------

std::uint32_t sp_frest(std::uint32_t a);
std::uint32_t sp_frsqest(std::uint32_t a);
Result32 sp_interpolate(std::uint32_t a, std::uint32_t b);

// --- conversions (convert.cpp) -----------------------------------------------

std::uint32_t sp_to_int(std::uint32_t a, int scale, bool is_signed);
Result32 int_to_sp(std::uint32_t a, int scale, bool is_signed);

// --- IEEE double precision (f64.cpp) -----------------------------------------

struct Result64 {
  std::uint64_t value = 0;
  std::uint32_t flags = 0;  // kDp*
};

Result64 dp_add(std::uint64_t a, std::uint64_t b, bool subtract, Round mode);
Result64 dp_mul(std::uint64_t a, std::uint64_t b, Round mode);
// a * b + c (or - c); negate_result is applied after rounding, except to a NaN.
Result64 dp_madd(std::uint64_t a, std::uint64_t b, std::uint64_t c, bool subtract,
                 bool negate_result, Round mode);
Result64 dp_from_sp(std::uint32_t a);               // fesd: IEEE single input
Result32 sp_from_dp(std::uint64_t a, Round mode);   // frds: IEEE single result, kDp* flags
Result64 dp_equal(std::uint64_t a, std::uint64_t b, bool magnitude);    // all ones or zero
Result64 dp_greater(std::uint64_t a, std::uint64_t b, bool magnitude);  // all ones or zero
bool dp_test_special(std::uint64_t a, unsigned mask);                   // dftsv

}  // namespace spu::sf
