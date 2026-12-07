// Double precision (spec: SPU ISA v1.2 section 9.2) with the choices the SPE
// hardware makes where the ISA leaves them open (ref: Mueller et al., "The
// Vector Floating-Point Unit in a Synergistic Processor Element of a CELL
// Processor", ARITH-17): denormal operands are zeros of the same sign, and every
// NaN result is the default NaN. Denormal results are IEEE. The paper describes
// the Cell/B.E.; for PowerXCell 8i this is assumed.
#include "softfloat.hpp"

namespace spu::sf {
namespace {

struct Format {
  int precision;  // significand bits, with the implied one
  int emax;       // also the bias; emin = 1 - emax
};
constexpr Format kDouble{53, 1023};
constexpr Format kSingle{24, 127};

constexpr std::uint64_t kSignBit = 0x8000000000000000u;
constexpr std::uint64_t kInfinity = 0x7FF0000000000000u;
constexpr std::uint64_t kQuietBit = 0x0008000000000000u;
constexpr std::uint64_t kDefaultNan = kInfinity | kQuietBit;

bool is_nan(std::uint64_t v) { return (v & ~kSignBit) > kInfinity; }
bool is_snan(std::uint64_t v) { return is_nan(v) && (v & kQuietBit) == 0; }
bool is_inf(std::uint64_t v) { return (v & ~kSignBit) == kInfinity; }
bool is_zero(std::uint64_t v) { return (v & ~kSignBit) == 0; }
bool is_denorm(std::uint64_t v) { return (v & kInfinity) == 0 && !is_zero(v); }
bool sign_of(std::uint64_t v) { return (v & kSignBit) != 0; }
std::uint64_t with_sign(bool sign, std::uint64_t v) { return sign ? kSignBit | v : v; }

std::uint64_t flush(std::uint64_t v, std::uint32_t& flags) {
  if (!is_denorm(v)) return v;
  flags |= kDpDenorm;
  return v & kSignBit;
}

// A finite nonzero normal value.
Exact unpack(std::uint64_t v) {
  return {sign_of(v), static_cast<int>((v >> 52) & 0x7FF) - 1075,
          (v & 0x000FFFFFFFFFFFFFu) | 0x0010000000000000u};
}

// Rounds a nonzero exact value into `format`. Underflow is tiny before rounding
// and inexact (spec).
Result64 round_pack(const Exact& v, const Format& format, Round mode) {
  const int top = msb(v.sig);
  const int e = top + v.exp;
  const int emin = 1 - format.emax;
  const bool tiny = e < emin;
  int lsb = (tiny ? emin : e) - (format.precision - 1);
  const int drop = lsb - v.exp;

  std::uint64_t kept = 0;
  bool half = false, below = false;
  if (drop <= 0) {
    kept = static_cast<std::uint64_t>(v.sig << -drop);
  } else if (drop >= 128) {
    below = true;
  } else {
    kept = static_cast<std::uint64_t>(v.sig >> drop);
    half = ((v.sig >> (drop - 1)) & 1) != 0;
    below = (v.sig & ((u128{1} << (drop - 1)) - 1)) != 0;
  }
  const bool inexact = half || below;
  bool up = false;
  switch (mode) {
    case Round::Nearest:
      up = half && (below || (kept & 1) != 0);
      break;
    case Round::Zero:
      break;
    case Round::Up:
      up = inexact && !v.sign;
      break;
    case Round::Down:
      up = inexact && v.sign;
      break;
  }
  if (up) ++kept;

  const std::uint64_t implied = std::uint64_t{1} << (format.precision - 1);
  if (kept == implied << 1) {
    kept >>= 1;
    ++lsb;
  }
  const std::uint32_t exponent_all = static_cast<std::uint32_t>(2 * format.emax + 1);
  const int width = format.precision == 53 ? 64 : 32;
  const std::uint64_t sign = v.sign ? std::uint64_t{1} << (width - 1) : 0;

  Result64 r;
  if (inexact) r.flags |= kDpInx;
  if (tiny && inexact) r.flags |= kDpUnf;
  std::uint64_t biased = 0;  // stays 0 for a denormal or zero result
  if (kept >= implied) biased = static_cast<std::uint64_t>(lsb + format.precision - 1 + format.emax);
  if (biased >= exponent_all) {
    r.flags |= kDpOvf | kDpInx;
    const bool to_infinity = mode == Round::Nearest || (mode == Round::Up && !v.sign) ||
                             (mode == Round::Down && v.sign);
    const std::uint64_t infinity = std::uint64_t{exponent_all} << (format.precision - 1);
    r.value = sign | (to_infinity ? infinity : infinity - 1);
    return r;
  }
  r.value = sign | (biased << (format.precision - 1)) | (kept & (implied - 1));
  return r;
}

// The sum of two terms that are finite or zero, with IEEE zero signs.
Result64 finite_sum(const Exact& x, const Exact& y, Round mode) {
  Exact sum;
  if (x.sig == 0 && y.sig == 0) {
    const bool sign = x.sign == y.sign ? x.sign : mode == Round::Down;
    return {with_sign(sign, 0), 0};
  }
  if (x.sig == 0)
    sum = y;
  else if (y.sig == 0)
    sum = x;
  else
    sum = add(x, y);
  if (sum.sig == 0) return {with_sign(mode == Round::Down, 0), 0};  // cancellation
  return round_pack(sum, kDouble, mode);
}

Exact term(std::uint64_t v) { return is_zero(v) ? Exact{sign_of(v), 0, 0} : unpack(v); }

// NaN operands: the default NaN, flagged as not propagated.
std::uint32_t nan_flags(std::uint64_t v) {
  return (is_nan(v) ? kDpNan : 0) | (is_snan(v) ? kDpInv : 0);
}

// Order key of a non-NaN value: sorts as the value, with -0 == +0.
bool key_less(std::uint64_t a, std::uint64_t b) {
  const auto key = [](std::uint64_t v) {
    const auto m = static_cast<std::int64_t>(v & ~kSignBit);
    return sign_of(v) ? -m : m;
  };
  return key(a) < key(b);
}

// Common to the compares: flush, and set INV for any NaN (spec).
bool compare_inputs(std::uint64_t& a, std::uint64_t& b, bool magnitude, std::uint32_t& flags) {
  a = flush(a, flags);
  b = flush(b, flags);
  if (is_nan(a) || is_nan(b)) {
    flags |= kDpInv;
    return false;
  }
  if (magnitude) {
    a &= ~kSignBit;
    b &= ~kSignBit;
  }
  return true;
}

}  // namespace

Result64 dp_add(std::uint64_t a, std::uint64_t b, bool subtract, Round mode) {
  std::uint32_t flags = nan_flags(a) | nan_flags(b);
  a = flush(a, flags);
  b = flush(b, flags);
  if (is_nan(a) || is_nan(b)) return {kDefaultNan, flags};
  if (subtract) b ^= kSignBit;
  if (is_inf(a) || is_inf(b)) {
    if (is_inf(a) && is_inf(b) && sign_of(a) != sign_of(b)) return {kDefaultNan, flags | kDpInv};
    return {is_inf(a) ? a : b, flags};
  }
  Result64 r = finite_sum(term(a), term(b), mode);
  r.flags |= flags;
  return r;
}

Result64 dp_mul(std::uint64_t a, std::uint64_t b, Round mode) {
  std::uint32_t flags = nan_flags(a) | nan_flags(b);
  a = flush(a, flags);
  b = flush(b, flags);
  if (is_nan(a) || is_nan(b)) return {kDefaultNan, flags};
  const bool sign = sign_of(a) != sign_of(b);
  if (is_inf(a) || is_inf(b)) {
    if (is_zero(a) || is_zero(b)) return {kDefaultNan, flags | kDpInv};
    return {with_sign(sign, kInfinity), flags};
  }
  if (is_zero(a) || is_zero(b)) return {with_sign(sign, 0), flags};
  const Exact x = unpack(a), y = unpack(b);
  Result64 r = round_pack({sign, x.exp + y.exp, x.sig * y.sig}, kDouble, mode);
  r.flags |= flags;
  return r;
}

Result64 dp_madd(std::uint64_t a, std::uint64_t b, std::uint64_t c, bool subtract,
                 bool negate_result, Round mode) {
  std::uint32_t flags = nan_flags(a) | nan_flags(b) | nan_flags(c);
  a = flush(a, flags);
  b = flush(b, flags);
  c = flush(c, flags);

  const bool product_sign = sign_of(a) != sign_of(b);
  const bool product_inf = is_inf(a) || is_inf(b);
  // Infinity times zero is invalid even when the addend is a NaN.
  if (product_inf && (is_zero(a) || is_zero(b))) return {kDefaultNan, flags | kDpInv};
  if (is_nan(a) || is_nan(b) || is_nan(c)) return {kDefaultNan, flags};
  if (subtract) c ^= kSignBit;

  Result64 r;
  if (product_inf || is_inf(c)) {
    if (product_inf && is_inf(c) && product_sign != sign_of(c))
      return {kDefaultNan, flags | kDpInv};
    r.value = product_inf ? with_sign(product_sign, kInfinity) : c;
  } else {
    Exact product{product_sign, 0, 0};
    if (!is_zero(a) && !is_zero(b)) {
      const Exact x = unpack(a), y = unpack(b);
      product = {product_sign, x.exp + y.exp, x.sig * y.sig};
    }
    r = finite_sum(product, term(c), mode);  // one rounding
  }
  r.flags |= flags;
  if (negate_result) r.value ^= kSignBit;
  return r;
}

Result64 dp_from_sp(std::uint32_t a) {
  const bool sign = (a >> 31) != 0;
  const std::uint32_t exponent = (a >> 23) & 0xFF;
  const std::uint32_t fraction = a & 0x007FFFFF;
  if (exponent == 0xFF) {
    if (fraction == 0) return {with_sign(sign, kInfinity), 0};
    const bool signaling = (fraction & 0x00400000) == 0;
    return {kDefaultNan, kDpNan | (signaling ? kDpInv : 0)};
  }
  if (exponent == 0)
    return {with_sign(sign, 0), fraction != 0 ? kDpDenorm : 0};
  return {with_sign(sign, (std::uint64_t{exponent} + 896) << 52 | std::uint64_t{fraction} << 29), 0};
}

Result32 sp_from_dp(std::uint64_t a, Round mode) {
  std::uint32_t flags = nan_flags(a);
  a = flush(a, flags);
  const std::uint32_t sign = sign_of(a) ? 0x80000000u : 0;
  if (is_nan(a)) return {0x7FC00000, flags};
  if (is_inf(a)) return {sign | 0x7F800000, flags};
  if (is_zero(a)) return {sign, flags};
  const Result64 r = round_pack(unpack(a), kSingle, mode);
  return {static_cast<std::uint32_t>(r.value), r.flags | flags};
}

Result64 dp_equal(std::uint64_t a, std::uint64_t b, bool magnitude) {
  std::uint32_t flags = 0;
  const bool ordered = compare_inputs(a, b, magnitude, flags);
  const bool equal = ordered && !key_less(a, b) && !key_less(b, a);
  return {equal ? ~std::uint64_t{0} : 0, flags};
}

Result64 dp_greater(std::uint64_t a, std::uint64_t b, bool magnitude) {
  std::uint32_t flags = 0;
  const bool ordered = compare_inputs(a, b, magnitude, flags);
  return {ordered && key_less(b, a) ? ~std::uint64_t{0} : 0, flags};
}

// Looks at the raw operand: denormals are one of the things it tests for.
bool dp_test_special(std::uint64_t a, unsigned mask) {
  const bool negative = sign_of(a);
  return ((mask & 0x40) != 0 && is_nan(a)) ||
         ((mask & 0x20) != 0 && is_inf(a) && !negative) ||
         ((mask & 0x10) != 0 && is_inf(a) && negative) ||
         ((mask & 0x08) != 0 && is_zero(a) && !negative) ||
         ((mask & 0x04) != 0 && is_zero(a) && negative) ||
         ((mask & 0x02) != 0 && is_denorm(a) && !negative) ||
         ((mask & 0x01) != 0 && is_denorm(a) && negative);
}

}  // namespace spu::sf
