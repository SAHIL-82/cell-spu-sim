// Floating point, estimates, conversions and the FPSCR (spec: SPU ISA v1.2
// chapter 9). The arithmetic is in ../softfloat; these handlers move lanes and
// collect exception flags.
#include "../softfloat/softfloat.hpp"
#include "handlers.hpp"

namespace spu::detail {
namespace {

using Insn = const DecodedInsn&;
using Ops = const Operands&;
using Ctx = const ExecContext&;
using Res = ExecResult&;

// f(slot) gives a Result32; its flags go to that slot's FPSCR bits.
template <class F>
void single(Res r, F f) {
  for (unsigned i = 0; i < 4; ++i) {
    const sf::Result32 x = f(i);
    r.rt.set_u32(i, x.value);
    r.fpscr.set_u32(i, r.fpscr.u32(i) | x.flags);
  }
}

// f(slice, rounding mode) gives a Result64; flags go to words 1 and 2.
template <class F>
void paired(Ctx c, Res r, F f) {
  for (unsigned i = 0; i < 2; ++i) {
    const sf::Result64 x = f(i, sf::rounding_mode(c.fpscr, i));
    r.rt.set_u64(i, x.value);
    r.fpscr.set_u32(i + 1, r.fpscr.u32(i + 1) | x.flags);
  }
}

template <bool Subtract>
void fadd(Insn, Ops o, Ctx, Res r) {
  single(r, [&](unsigned i) { return sf::sp_add(o.ra.u32(i), o.rb.u32(i), Subtract); });
}

template <bool NegateProduct, bool NegateAddend>
void fmadd(Insn, Ops o, Ctx, Res r) {
  single(r, [&](unsigned i) {
    return sf::sp_madd(o.ra.u32(i), o.rb.u32(i), o.rc.u32(i), NegateProduct, NegateAddend);
  });
}

template <bool (*Compare)(std::uint32_t, std::uint32_t, bool), bool Magnitude>
void fcompare(Insn, Ops o, Ctx, Res r) {
  r.rt = words([&](unsigned i) {
    return Compare(o.ra.u32(i), o.rb.u32(i), Magnitude) ? 0xFFFFFFFFu : 0u;
  });
}

template <std::uint32_t (*Estimate)(std::uint32_t)>
void estimate(Insn, Ops o, Ctx, Res r) {
  for (unsigned i = 0; i < 4; ++i) {
    r.rt.set_u32(i, Estimate(o.ra.u32(i)));
    if (sf::sp_is_zero(o.ra.u32(i))) r.fpscr.set_u32(3, r.fpscr.u32(3) | (sf::kSpDbz0 >> i));
  }
}

// ref: the project spec (CECHC04 probes). sh = biased exponent + 23 - I8.
constexpr int kUnmodeledShift = 264;
constexpr int kUnmodeledMaxImm = 14;

template <bool Signed>
void to_integer(Insn d, Ops o, Ctx, Res r) {
  const int imm = d.imm;
  for (unsigned i = 0; i < 4; ++i) {
    const std::uint32_t a = o.ra.u32(i);
    r.rt.set_u32(i, sf::sp_to_int(a, 173 - imm, Signed));
    const int shift = static_cast<int>((a >> 23) & 0xFF) + 23 - imm;
    if (imm <= kUnmodeledMaxImm && shift >= kUnmodeledShift)
      r.unmodeled_lanes = static_cast<std::uint8_t>(r.unmodeled_lanes | (1u << i));
  }
}

template <bool Signed>
void from_integer(Insn d, Ops o, Ctx, Res r) {
  single(r, [&](unsigned i) { return sf::int_to_sp(o.ra.u32(i), 155 - d.imm, Signed); });
}

template <bool Subtract>
void dadd(Insn, Ops o, Ctx c, Res r) {
  paired(c, r, [&](unsigned i, sf::Round mode) {
    return sf::dp_add(o.ra.u64(i), o.rb.u64(i), Subtract, mode);
  });
}

// The addend is RT.
template <bool Subtract, bool NegateResult>
void dmadd(Insn, Ops o, Ctx c, Res r) {
  paired(c, r, [&](unsigned i, sf::Round mode) {
    return sf::dp_madd(o.ra.u64(i), o.rb.u64(i), o.rt.u64(i), Subtract, NegateResult, mode);
  });
}

template <sf::Result64 (*Compare)(std::uint64_t, std::uint64_t, bool), bool Magnitude>
void dcompare(Insn, Ops o, Ctx c, Res r) {
  paired(c, r, [&](unsigned i, sf::Round) {
    return Compare(o.ra.u64(i), o.rb.u64(i), Magnitude);
  });
}

}  // namespace

void register_float(HandlerTable& table) {
  using enum Opcode;
  set(table, i_fa, fadd<false>);
  set(table, i_fs, fadd<true>);
  set(table, i_fm, [](Insn, Ops o, Ctx, Res r) {
    single(r, [&](unsigned i) { return sf::sp_mul(o.ra.u32(i), o.rb.u32(i)); });
  });
  set(table, i_fma, fmadd<false, false>);   //  a*b + c
  set(table, i_fms, fmadd<false, true>);    //  a*b - c
  set(table, i_fnms, fmadd<true, false>);   //  c - a*b

  set(table, i_fceq, fcompare<sf::sp_equal, false>);
  set(table, i_fcmeq, fcompare<sf::sp_equal, true>);
  set(table, i_fcgt, fcompare<sf::sp_greater, false>);
  set(table, i_fcmgt, fcompare<sf::sp_greater, true>);

  set(table, i_frest, estimate<sf::sp_frest>);
  set(table, i_frsqest, estimate<sf::sp_frsqest>);
  set(table, i_fi, [](Insn, Ops o, Ctx, Res r) {
    single(r, [&](unsigned i) { return sf::sp_interpolate(o.ra.u32(i), o.rb.u32(i)); });
  });

  set(table, i_cflts, to_integer<true>);
  set(table, i_cfltu, to_integer<false>);
  set(table, i_csflt, from_integer<true>);
  set(table, i_cuflt, from_integer<false>);

  set(table, i_dfa, dadd<false>);
  set(table, i_dfs, dadd<true>);
  set(table, i_dfm, [](Insn, Ops o, Ctx c, Res r) {
    paired(c, r, [&](unsigned i, sf::Round mode) {
      return sf::dp_mul(o.ra.u64(i), o.rb.u64(i), mode);
    });
  });
  set(table, i_dfma, dmadd<false, false>);
  set(table, i_dfms, dmadd<true, false>);
  set(table, i_dfnma, dmadd<false, true>);  // -(a*b + t)
  set(table, i_dfnms, dmadd<true, true>);   // -(a*b - t)

  set(table, i_dfceq, dcompare<sf::dp_equal, false>);
  set(table, i_dfcmeq, dcompare<sf::dp_equal, true>);
  set(table, i_dfcgt, dcompare<sf::dp_greater, false>);
  set(table, i_dfcmgt, dcompare<sf::dp_greater, true>);
  set(table, i_dftsv, [](Insn d, Ops o, Ctx, Res r) {
    const auto mask = static_cast<unsigned>(d.imm) & 0x7Fu;
    for (unsigned i = 0; i < 2; ++i)
      r.rt.set_u64(i, sf::dp_test_special(o.ra.u64(i), mask) ? ~std::uint64_t{0} : 0);
  });

  // The single-precision operand or result is the left word of each doubleword.
  set(table, i_fesd, [](Insn, Ops o, Ctx c, Res r) {
    paired(c, r, [&](unsigned i, sf::Round) { return sf::dp_from_sp(o.ra.u32(2 * i)); });
  });
  set(table, i_frds, [](Insn, Ops o, Ctx c, Res r) {
    paired(c, r, [&](unsigned i, sf::Round mode) {
      const sf::Result32 x = sf::sp_from_dp(o.ra.u64(i), mode);
      return sf::Result64{std::uint64_t{x.value} << 32, x.flags};
    });
  });

  set(table, i_fscrrd, [](Insn, Ops, Ctx c, Res r) { r.rt = c.fpscr; });
  set(table, i_fscrwr, [](Insn, Ops o, Ctx, Res r) {
    r.fpscr = o.ra;
    r.write_fpscr = true;
  });
}

}  // namespace spu::detail
