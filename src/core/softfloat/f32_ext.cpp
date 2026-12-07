// Extended-range single precision (spec: SPU ISA v1.2 section 9.1): exponent 255
// is an ordinary exponent, denormals are zero, results are the exact value
// truncated toward zero, and a zero result is positive.
#include "softfloat.hpp"

namespace spu::sf {
namespace {

// A nonzero (not flushed) operand.
Exact unpack(std::uint32_t v) {
  return {(v >> 31) != 0, static_cast<int>((v >> 23) & 0xFF) - 150, (v & 0x007FFFFF) | 0x00800000};
}

// Order key: a signed integer that sorts as the flushed value does.
std::int64_t key(std::uint32_t v, bool magnitude) {
  if (sp_is_zero(v)) return 0;
  const auto m = static_cast<std::int64_t>(v & 0x7FFFFFFF);
  return !magnitude && (v >> 31) != 0 ? -m : m;
}

}  // namespace

Result32 sp_pack(const Exact& v) {
  if (v.sig == 0) return {};
  const int top = msb(v.sig);
  const int biased = top + v.exp + 127;
  const std::uint32_t sign = v.sign ? 0x80000000u : 0;
  if (biased < 1) return {0, kSpUnf | kSpDiff};
  if (biased > 255) return {sign | kSmax, kSpOvf | kSpDiff};

  const int drop = top - 23;
  const auto mantissa =
      static_cast<std::uint32_t>(drop > 0 ? v.sig >> drop : v.sig << -drop);
  const bool truncated = drop > 0 && (v.sig & ((u128{1} << drop) - 1)) != 0;
  Result32 r{sign | (static_cast<std::uint32_t>(biased) << 23) | (mantissa & 0x007FFFFF), 0};
  if (biased == 255) {
    r.flags |= kSpDiff;
    // Overflow is judged before rounding: anything above Smax.
    if ((r.value & kSmax) == kSmax && truncated) r.flags |= kSpOvf;
  }
  return r;
}

Result32 sp_madd(std::uint32_t a, std::uint32_t b, std::uint32_t c, bool negate_product,
                 bool negate_addend) {
  const std::uint32_t flags = sp_input_diff(a) | sp_input_diff(b) | sp_input_diff(c);

  Exact product;  // exact and unbounded in range (spec)
  if (!sp_is_zero(a) && !sp_is_zero(b)) {
    const Exact x = unpack(a), y = unpack(b);
    product = {(x.sign != y.sign) != negate_product, x.exp + y.exp, x.sig * y.sig};
  }
  Exact addend;
  if (!sp_is_zero(c)) {
    addend = unpack(c);
    addend.sign = addend.sign != negate_addend;
  }

  const Exact sum = product.sig == 0 ? addend : addend.sig == 0 ? product : add(product, addend);
  Result32 r = sp_pack(sum);
  r.flags |= flags;
  return r;
}

Result32 sp_add(std::uint32_t a, std::uint32_t b, bool subtract) {
  constexpr std::uint32_t kOne = 0x3F800000;
  return sp_madd(a, kOne, b, false, subtract);
}

Result32 sp_mul(std::uint32_t a, std::uint32_t b) { return sp_madd(a, b, 0, false, false); }

bool sp_equal(std::uint32_t a, std::uint32_t b, bool magnitude) {
  return key(a, magnitude) == key(b, magnitude);
}

bool sp_greater(std::uint32_t a, std::uint32_t b, bool magnitude) {
  return key(a, magnitude) > key(b, magnitude);
}

}  // namespace spu::sf
