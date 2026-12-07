#pragma once

// Test oracle, independent of src/core/softfloat: every finite value is a wide
// fixed-point integer, so products and sums are exact; rounding then picks bits.
#include <array>
#include <cstddef>
#include <cstdint>

namespace spu::test {

// Magnitude in units of 2^-Bias, plus a sign.
template <std::size_t Limbs, int Bias>
struct Wide {
  std::array<std::uint64_t, Limbs> limb{};
  bool negative = false;

  bool bit(int i) const {
    if (i < 0) return false;
    return (limb[static_cast<std::size_t>(i / 64)] >> (i % 64)) & 1u;
  }
  int top() const {  // -1 for zero
    for (int i = static_cast<int>(Limbs) * 64 - 1; i >= 0; --i)
      if (bit(i)) return i;
    return -1;
  }
  bool any_below(int n) const {
    for (int i = 0; i < n; ++i)
      if (bit(i)) return true;
    return false;
  }

  // (ma * mb) * 2^exp
  static Wide product(bool neg, std::uint64_t ma, std::uint64_t mb, int exp) {
    Wide r;
    r.negative = neg;
    for (int i = 0; i < 64; ++i) {
      if (((mb >> i) & 1u) == 0) continue;
      for (int k = 0; k < 64; ++k) {
        if (((ma >> k) & 1u) == 0) continue;
        Wide one;
        const int at = i + k + exp + Bias;
        one.limb[static_cast<std::size_t>(at / 64)] = std::uint64_t{1} << (at % 64);
        r.add_magnitude(one);
      }
    }
    return r;
  }

  void add_magnitude(const Wide& o) {
    std::uint64_t carry = 0;
    for (std::size_t i = 0; i < Limbs; ++i) {
      const std::uint64_t s = limb[i] + o.limb[i];
      const std::uint64_t t = s + carry;
      carry = (s < limb[i]) || (t < s) ? 1 : 0;
      limb[i] = t;
    }
  }
  void subtract_magnitude(const Wide& o) {  // requires |this| >= |o|
    std::uint64_t borrow = 0;
    for (std::size_t i = 0; i < Limbs; ++i) {
      const std::uint64_t d = limb[i] - o.limb[i];
      const std::uint64_t e = d - borrow;
      borrow = (limb[i] < o.limb[i]) || (d < borrow) ? 1 : 0;
      limb[i] = e;
    }
  }
  bool magnitude_less(const Wide& o) const {
    for (std::size_t i = Limbs; i-- > 0;)
      if (limb[i] != o.limb[i]) return limb[i] < o.limb[i];
    return false;
  }

  static Wide sum(Wide a, Wide b) {
    if (a.negative == b.negative) {
      a.add_magnitude(b);
      return a;
    }
    if (a.magnitude_less(b)) {
      b.subtract_magnitude(a);
      return b;
    }
    a.subtract_magnitude(b);
    return a;
  }
};

struct Expected {
  std::uint64_t value = 0;
  std::uint32_t flags = 0;
};

// --- extended-range single: a * b + c ----------------------------------------

using WideSp = Wide<10, 300>;

// Flags: 4 OVF, 2 UNF, 1 DIFF (FPSCR order).
inline Expected model_fma(std::uint32_t a, std::uint32_t b, std::uint32_t c, bool neg_product,
                          bool neg_addend) {
  const auto exp = [](std::uint32_t v) { return static_cast<int>((v >> 23) & 0xFF); };
  const auto mant = [&](std::uint32_t v) -> std::uint64_t {
    return exp(v) == 0 ? 0 : (v & 0x7FFFFF) | 0x800000;
  };
  Expected r;
  for (const std::uint32_t v : {a, b, c})
    if (exp(v) == 255 || (exp(v) == 0 && (v & 0x7FFFFF) != 0)) r.flags |= 1;

  const bool ps = (((a ^ b) >> 31) != 0) != neg_product;
  const bool cs = ((c >> 31) != 0) != neg_addend;
  const WideSp s = WideSp::sum(WideSp::product(ps, mant(a), mant(b), exp(a) + exp(b) - 300),
                               WideSp::product(cs, mant(c), 1, exp(c) - 150));
  const int top = s.top();
  if (top < 0) return r;
  const std::uint32_t sign = s.negative ? 0x80000000u : 0;
  const int e = top - 300;
  if (e < -126) return {0, r.flags | 3};
  std::uint32_t m = 0;
  for (int i = 0; i < 24; ++i) m = (m << 1) | (s.bit(top - i) ? 1 : 0);
  const bool lost = s.any_below(top - 23);
  if (e > 128 || (e == 128 && m == 0xFFFFFF && lost)) return {sign | 0x7FFFFFFFu, r.flags | 5};
  if (e == 128) r.flags |= 1;
  r.value = sign | (static_cast<std::uint32_t>(e + 127) << 23) | (m & 0x7FFFFF);
  return r;
}

// --- IEEE double: a * b + c, normal or zero operands -------------------------

using WideDp = Wide<68, 2150>;

// mode: 0 nearest, 1 zero, 2 up, 3 down. Flags are the FPSCR word-1 bits.
inline Expected model_dp_round(const WideDp& s, unsigned mode) {
  const int top = s.top();
  const int e = top - 2150;
  const bool tiny = e < -1022;
  const int lsb = (tiny ? -1022 : e) - 52 + 2150;  // bit index of the result's ulp
  std::uint64_t m = 0;
  for (int i = top; i >= lsb; --i) m = (m << 1) | (s.bit(i) ? 1 : 0);
  const bool half = s.bit(lsb - 1);
  const bool below = s.any_below(lsb - 1);
  const bool inexact = half || below;
  const bool up = (mode == 0 && half && (below || (m & 1))) ||
                  (mode == 2 && inexact && !s.negative) || (mode == 3 && inexact && s.negative);
  m += up ? 1 : 0;
  Expected r;
  if (inexact) r.flags |= 0x800;
  if (inexact && tiny) r.flags |= 0x1000;
  // Adding the exponent field to m lets a carry move into the exponent.
  const std::int64_t biased_lsb = (tiny ? -1022 : e) + 1022;
  std::uint64_t value = (static_cast<std::uint64_t>(biased_lsb) << 52) + m;
  if (e > 1023 || value >= 0x7FF0000000000000u) {
    r.flags |= 0x2800;
    const bool inf = mode == 0 || (mode == 2 && !s.negative) || (mode == 3 && s.negative);
    value = inf ? 0x7FF0000000000000u : 0x7FEFFFFFFFFFFFFFu;
  }
  r.value = value | (s.negative ? 0x8000000000000000u : 0);
  return r;
}

inline Expected model_dfma(std::uint64_t a, std::uint64_t b, std::uint64_t c, unsigned mode) {
  const auto exp = [](std::uint64_t v) { return static_cast<int>((v >> 52) & 0x7FF); };
  const auto mant = [&](std::uint64_t v) -> std::uint64_t {
    return exp(v) == 0 ? 0 : (v & 0xFFFFFFFFFFFFFu) | 0x10000000000000u;
  };
  const bool ps = ((a ^ b) >> 63) != 0;
  const bool cs = (c >> 63) != 0;
  const WideDp p = WideDp::product(ps, mant(a), mant(b), exp(a) + exp(b) - 2150);
  const WideDp q = WideDp::product(cs, mant(c), 1, exp(c) - 1075);
  const WideDp s = WideDp::sum(p, q);
  if (s.top() < 0) {
    const bool both_zero = p.top() < 0 && q.top() < 0;
    const bool negative = both_zero && ps == cs ? ps : mode == 3;
    return {negative ? 0x8000000000000000u : 0, 0};
  }
  return model_dp_round(s, mode);
}

}  // namespace spu::test
