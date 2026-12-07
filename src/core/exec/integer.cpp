// Constants, integer and logical arithmetic, multiplies and compares (spec: SPU
// ISA v1.2 chapters 4, 5 and 7).
#include <bit>

#include "handlers.hpp"

namespace spu::detail {

#define SPU_OP(name)                                                                 \
  set(table, Opcode::name, [](const DecodedInsn& d, const Operands& o, const ExecContext&, \
                              ExecResult& r)

// Per-lane binary operations. `x` is the RA lane, `y` the RB lane or immediate.
#define SPU_W_RR(name, expr)                                  \
  SPU_OP(name) {                                              \
    (void)d;                                                  \
    r.rt = words([&](unsigned i) -> std::uint32_t {           \
      const std::uint32_t x = o.ra.u32(i), y = o.rb.u32(i);   \
      return expr;                                            \
    });                                                       \
  })
#define SPU_H_RR(name, expr)                                  \
  SPU_OP(name) {                                              \
    (void)d;                                                  \
    r.rt = halves([&](unsigned i) -> std::uint32_t {          \
      const std::uint32_t x = o.ra.u16(i), y = o.rb.u16(i);   \
      return expr;                                            \
    });                                                       \
  })
#define SPU_B_RR(name, expr)                                  \
  SPU_OP(name) {                                              \
    (void)d;                                                  \
    r.rt = bytes([&](unsigned i) -> std::uint32_t {           \
      const std::uint32_t x = o.ra.u8(i), y = o.rb.u8(i);     \
      return expr;                                            \
    });                                                       \
  })
// I10 sign-extended to the lane width; byte forms keep its low 8 bits.
#define SPU_W_RI(name, expr)                                          \
  SPU_OP(name) {                                                      \
    r.rt = words([&](unsigned i) -> std::uint32_t {                   \
      const std::uint32_t x = o.ra.u32(i);                            \
      const std::uint32_t y = static_cast<std::uint32_t>(d.imm);      \
      return expr;                                                    \
    });                                                               \
  })
#define SPU_H_RI(name, expr)                                          \
  SPU_OP(name) {                                                      \
    r.rt = halves([&](unsigned i) -> std::uint32_t {                  \
      const std::uint32_t x = o.ra.u16(i);                            \
      const std::uint32_t y = static_cast<std::uint32_t>(d.imm) & 0xFFFFu; \
      return expr;                                                    \
    });                                                               \
  })
#define SPU_B_RI(name, expr)                                          \
  SPU_OP(name) {                                                      \
    r.rt = bytes([&](unsigned i) -> std::uint32_t {                   \
      const std::uint32_t x = o.ra.u8(i);                             \
      const std::uint32_t y = static_cast<std::uint32_t>(d.imm) & 0xFFu; \
      return expr;                                                    \
    });                                                               \
  })

namespace {
constexpr std::uint32_t mask_if(bool condition) { return condition ? 0xFFFFFFFFu : 0u; }
constexpr std::uint32_t mul_s16(std::uint32_t a, std::uint32_t b) {
  return static_cast<std::uint32_t>(s16_of(a) * s16_of(b));
}
constexpr std::uint32_t mul_u16(std::uint32_t a, std::uint32_t b) {
  return (a & 0xFFFFu) * (b & 0xFFFFu);
}
constexpr std::uint32_t carry(std::uint32_t a, std::uint32_t b, std::uint32_t c) {
  return static_cast<std::uint32_t>((std::uint64_t{a} + b + c) >> 32);
}
}  // namespace

void register_integer(HandlerTable& table) {
  using enum Opcode;

  // --- constants -------------------------------------------------------------
  SPU_OP(i_il) {
    (void)o;
    r.rt = words([&](unsigned) { return static_cast<std::uint32_t>(d.imm); });
  });
  SPU_OP(i_ilh) {
    (void)o;
    r.rt = halves([&](unsigned) { return static_cast<std::uint32_t>(d.imm); });
  });
  SPU_OP(i_ilhu) {
    (void)o;
    r.rt = words([&](unsigned) { return static_cast<std::uint32_t>(d.imm) << 16; });
  });
  SPU_OP(i_ila) {
    (void)o;
    r.rt = words([&](unsigned) { return static_cast<std::uint32_t>(d.imm); });
  });
  SPU_OP(i_iohl) {
    const std::uint32_t low = static_cast<std::uint32_t>(d.imm) & 0xFFFFu;
    r.rt = words([&](unsigned i) { return o.rt.u32(i) | low; });
  });

  // --- add and subtract ------------------------------------------------------
  SPU_W_RR(i_a, x + y);
  SPU_H_RR(i_ah, x + y);
  SPU_W_RI(i_ai, x + y);
  SPU_H_RI(i_ahi, x + y);
  SPU_W_RR(i_sf, y - x);
  SPU_H_RR(i_sfh, y - x);
  SPU_W_RI(i_sfi, y - x);
  SPU_H_RI(i_sfhi, y - x);

  // Extended forms take their carry or borrow from bit 31 of each RT word.
  SPU_W_RR(i_addx, x + y + (o.rt.u32(i) & 1u));
  SPU_W_RR(i_sfx, y + ~x + (o.rt.u32(i) & 1u));
  SPU_W_RR(i_cg, carry(x, y, 0));
  SPU_W_RR(i_cgx, carry(x, y, o.rt.u32(i) & 1u));
  // Borrow generate is active low: 1 means "no borrow".
  SPU_W_RR(i_bg, y >= x ? 1u : 0u);
  SPU_W_RR(i_bgx, ((o.rt.u32(i) & 1u) != 0 ? y >= x : y > x) ? 1u : 0u);

  // --- multiplies ------------------------------------------------------------
  // Right halfwords are the low 16 bits of each word, left halfwords the high.
  SPU_W_RR(i_mpy, mul_s16(x, y));
  SPU_W_RR(i_mpyu, mul_u16(x, y));
  SPU_W_RI(i_mpyi, mul_s16(x, y));
  SPU_W_RI(i_mpyui, mul_u16(x, y));
  SPU_OP(i_mpya) {
    (void)d;
    r.rt = words([&](unsigned i) { return mul_s16(o.ra.u32(i), o.rb.u32(i)) + o.rc.u32(i); });
  });
  SPU_W_RR(i_mpys, static_cast<std::uint32_t>(s16_of(mul_s16(x, y) >> 16)));
  SPU_W_RR(i_mpyh, mul_u16(x >> 16, y) << 16);
  SPU_W_RR(i_mpyhh, mul_s16(x >> 16, y >> 16));
  SPU_W_RR(i_mpyhhu, mul_u16(x >> 16, y >> 16));
  SPU_W_RR(i_mpyhha, mul_s16(x >> 16, y >> 16) + o.rt.u32(i));
  SPU_W_RR(i_mpyhhau, mul_u16(x >> 16, y >> 16) + o.rt.u32(i));

  // --- extend, count, byte arithmetic ----------------------------------------
  SPU_OP(i_xsbh) {
    (void)d;
    r.rt = halves([&](unsigned i) { return static_cast<std::uint32_t>(s8_of(o.ra.u16(i))); });
  });
  SPU_OP(i_xshw) {
    (void)d;
    r.rt = words([&](unsigned i) { return static_cast<std::uint32_t>(s16_of(o.ra.u32(i))); });
  });
  SPU_OP(i_xswd) {
    (void)d;
    for (unsigned i = 0; i < 2; ++i) {
      const std::int64_t low = s32_of(o.ra.u32(2 * i + 1));
      r.rt.set_u64(i, static_cast<std::uint64_t>(low));
    }
  });
  SPU_OP(i_clz) {
    (void)d;
    r.rt = words([&](unsigned i) { return std::countl_zero(o.ra.u32(i)); });
  });
  SPU_OP(i_cntb) {
    (void)d;
    r.rt = bytes([&](unsigned i) {
      return static_cast<std::uint32_t>(std::popcount(o.ra.u8(i)));
    });
  });
  SPU_B_RR(i_avgb, (x + y + 1) >> 1);
  SPU_B_RR(i_absdb, y > x ? y - x : x - y);
  SPU_OP(i_sumb) {
    (void)d;
    const auto sum = [](const Vec128& v, unsigned word) {
      std::uint32_t s = 0;
      for (unsigned k = 0; k < 4; ++k) s += v.u8(4 * word + k);
      return s;
    };
    // Per word: RB's sum on the left, RA's on the right.
    r.rt = words([&](unsigned i) { return (sum(o.rb, i) << 16) | sum(o.ra, i); });
  });
  SPU_OP(i_orx) {
    (void)d;
    r.rt = scalar(o.ra.u32(0) | o.ra.u32(1) | o.ra.u32(2) | o.ra.u32(3));
  });

  // --- logical ----------------------------------------------------------------
  SPU_W_RR(i_and, x & y);
  SPU_W_RR(i_andc, x & ~y);
  SPU_W_RI(i_andi, x & y);
  SPU_H_RI(i_andhi, x & y);
  SPU_B_RI(i_andbi, x & y);
  SPU_W_RR(i_or, x | y);
  SPU_W_RR(i_orc, x | ~y);
  SPU_W_RI(i_ori, x | y);
  SPU_H_RI(i_orhi, x | y);
  SPU_B_RI(i_orbi, x | y);
  SPU_W_RR(i_xor, x ^ y);
  SPU_W_RI(i_xori, x ^ y);
  SPU_H_RI(i_xorhi, x ^ y);
  SPU_B_RI(i_xorbi, x ^ y);
  SPU_W_RR(i_eqv, x ^ ~y);
  SPU_W_RR(i_nand, ~(x & y));
  SPU_W_RR(i_nor, ~(x | y));
  SPU_OP(i_selb) {
    (void)d;
    r.rt = words([&](unsigned i) {
      const std::uint32_t c = o.rc.u32(i);
      return (o.ra.u32(i) & ~c) | (o.rb.u32(i) & c);
    });
  });

  // --- compares: all ones or all zeros per lane ------------------------------
  SPU_W_RR(i_ceq, mask_if(x == y));
  SPU_H_RR(i_ceqh, mask_if(x == y));
  SPU_B_RR(i_ceqb, mask_if(x == y));
  SPU_W_RI(i_ceqi, mask_if(x == y));
  SPU_H_RI(i_ceqhi, mask_if(x == y));
  SPU_B_RI(i_ceqbi, mask_if(x == y));
  SPU_W_RR(i_cgt, mask_if(s32_of(x) > s32_of(y)));
  SPU_H_RR(i_cgth, mask_if(s16_of(x) > s16_of(y)));
  SPU_B_RR(i_cgtb, mask_if(s8_of(x) > s8_of(y)));
  SPU_W_RI(i_cgti, mask_if(s32_of(x) > s32_of(y)));
  SPU_H_RI(i_cgthi, mask_if(s16_of(x) > s16_of(y)));
  SPU_B_RI(i_cgtbi, mask_if(s8_of(x) > s8_of(y)));
  SPU_W_RR(i_clgt, mask_if(x > y));
  SPU_H_RR(i_clgth, mask_if(x > y));
  SPU_B_RR(i_clgtb, mask_if(x > y));
  SPU_W_RI(i_clgti, mask_if(x > y));
  SPU_H_RI(i_clgthi, mask_if(x > y));
  SPU_B_RI(i_clgtbi, mask_if(x > y));
}

}  // namespace spu::detail
