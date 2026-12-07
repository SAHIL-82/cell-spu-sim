// Shifts, rotates, shuffle, form-select-mask and gather (spec: SPU ISA v1.2
// chapters 5 and 6). Every count is reduced with the ISA's own mask; the host's
// shift behaviour is never relied on.
#include <bit>

#include "handlers.hpp"

namespace spu::detail {
namespace {

// --- element shifts ----------------------------------------------------------

template <unsigned Width>
constexpr std::uint32_t kElementMask = Width == 32 ? 0xFFFFFFFFu : 0xFFFFu;

template <unsigned Width>
std::uint32_t shl(std::uint32_t x, std::uint32_t count) {
  const std::uint32_t s = count & (2 * Width - 1);
  return s < Width ? (x << s) & kElementMask<Width> : 0u;
}
template <unsigned Width>
std::uint32_t rot(std::uint32_t x, std::uint32_t count) {
  const std::uint32_t s = count & (Width - 1);
  return s == 0 ? x : ((x << s) | (x >> (Width - s))) & kElementMask<Width>;
}
// "Rotate and mask": a right shift by the two's complement of the count.
template <unsigned Width>
std::uint32_t rotm(std::uint32_t x, std::uint32_t count) {
  const std::uint32_t s = (0u - count) & (2 * Width - 1);
  return s < Width ? x >> s : 0u;
}
template <unsigned Width>
std::uint32_t rotma(std::uint32_t x, std::uint32_t count) {
  const std::uint32_t s = (0u - count) & (2 * Width - 1);
  const std::int32_t v = Width == 32 ? s32_of(x) : s16_of(x);
  return static_cast<std::uint32_t>(v >> (s < Width ? s : Width - 1)) & kElementMask<Width>;
}

using ElementOp = std::uint32_t (*)(std::uint32_t, std::uint32_t);

template <ElementOp Op>
void words_by_register(const DecodedInsn&, const Operands& o, const ExecContext&, ExecResult& r) {
  r.rt = words([&](unsigned i) { return Op(o.ra.u32(i), o.rb.u32(i)); });
}
template <ElementOp Op>
void words_by_immediate(const DecodedInsn& d, const Operands& o, const ExecContext&,
                        ExecResult& r) {
  r.rt = words([&](unsigned i) { return Op(o.ra.u32(i), static_cast<std::uint32_t>(d.imm)); });
}
template <ElementOp Op>
void halves_by_register(const DecodedInsn&, const Operands& o, const ExecContext&, ExecResult& r) {
  r.rt = halves([&](unsigned i) { return Op(o.ra.u16(i), o.rb.u16(i)); });
}
template <ElementOp Op>
void halves_by_immediate(const DecodedInsn& d, const Operands& o, const ExecContext&,
                         ExecResult& r) {
  r.rt = halves([&](unsigned i) { return Op(o.ra.u16(i), static_cast<std::uint32_t>(d.imm)); });
}

// --- quadword shifts ---------------------------------------------------------

// Bit counts here are 0..7.
Vec128 shift_bits_left(const Vec128& v, unsigned s, bool rotate) {
  const std::uint64_t hi = v.u64(0), lo = v.u64(1);
  if (s == 0) return v;
  Vec128 r;
  r.set_u64(0, (hi << s) | (lo >> (64 - s)));
  r.set_u64(1, (lo << s) | (rotate ? hi >> (64 - s) : 0));
  return r;
}
Vec128 shift_bits_right(const Vec128& v, unsigned s) {
  const std::uint64_t hi = v.u64(0), lo = v.u64(1);
  if (s == 0) return v;
  Vec128 r;
  r.set_u64(0, hi >> s);
  r.set_u64(1, (lo >> s) | (hi << (64 - s)));
  return r;
}
// Byte counts are 0..31; 16 or more leaves nothing.
Vec128 shift_bytes_left(const Vec128& v, unsigned s) {
  return bytes([&](unsigned i) -> std::uint32_t { return i + s < 16 ? v.u8(i + s) : 0u; });
}
Vec128 shift_bytes_right(const Vec128& v, unsigned s) {
  return bytes([&](unsigned i) -> std::uint32_t { return i >= s ? v.u8(i - s) : 0u; });
}
Vec128 rotate_bytes_left(const Vec128& v, unsigned s) {
  return bytes([&](unsigned i) { return v.u8((i + s) & 15u); });
}

// The count source: RB's preferred word, or the immediate.
std::uint32_t reg_count(const Operands& o) { return o.rb.preferred_u32(); }
std::uint32_t imm_count(const DecodedInsn& d) { return static_cast<std::uint32_t>(d.imm); }

// --- masks and gathers -------------------------------------------------------

// Bit (Lanes-1) of `bits` controls lane 0.
bool lane_bit(std::uint32_t bits, unsigned lanes, unsigned i) {
  return ((bits >> (lanes - 1 - i)) & 1u) != 0;
}
Vec128 byte_mask(std::uint32_t bits) {
  return bytes([&](unsigned i) { return lane_bit(bits, 16, i) ? 0xFFu : 0u; });
}

// --- insertion controls (generate controls for insertion) --------------------

// `size` is 1, 2, 4 or 8 bytes. The mask copies RB (0x10..0x1F) except for the
// element at the aligned address, which takes RA's preferred slot.
Vec128 insertion_control(std::uint32_t address, unsigned size) {
  const unsigned at = address & 15u & ~(size - 1);
  const unsigned first = size == 8 ? 0 : 4 - size;  // preferred slot within RA
  return bytes([&](unsigned i) {
    return i >= at && i < at + size ? first + (i - at) : 0x10u + i;
  });
}

template <unsigned Size>
void control_d_form(const DecodedInsn& d, const Operands& o, const ExecContext&, ExecResult& r) {
  r.rt = insertion_control(o.ra.preferred_u32() + static_cast<std::uint32_t>(d.imm), Size);
}
template <unsigned Size>
void control_x_form(const DecodedInsn&, const Operands& o, const ExecContext&, ExecResult& r) {
  r.rt = insertion_control(o.ra.preferred_u32() + o.rb.preferred_u32(), Size);
}

}  // namespace

#define SPU_OP(name)                                                                      \
  set(table, Opcode::name, [](const DecodedInsn& d, const Operands& o, const ExecContext&, \
                              ExecResult& r)
#define SPU_QUAD(name, expr) \
  SPU_OP(name) {             \
    (void)d;                 \
    (void)o;                 \
    r.rt = expr;             \
  })

void register_permute(HandlerTable& table) {
  using enum Opcode;

  set(table, i_shl, words_by_register<shl<32>>);
  set(table, i_shli, words_by_immediate<shl<32>>);
  set(table, i_rot, words_by_register<rot<32>>);
  set(table, i_roti, words_by_immediate<rot<32>>);
  set(table, i_rotm, words_by_register<rotm<32>>);
  set(table, i_rotmi, words_by_immediate<rotm<32>>);
  set(table, i_rotma, words_by_register<rotma<32>>);
  set(table, i_rotmai, words_by_immediate<rotma<32>>);
  set(table, i_shlh, halves_by_register<shl<16>>);
  set(table, i_shlhi, halves_by_immediate<shl<16>>);
  set(table, i_roth, halves_by_register<rot<16>>);
  set(table, i_rothi, halves_by_immediate<rot<16>>);
  set(table, i_rothm, halves_by_register<rotm<16>>);
  set(table, i_rothmi, halves_by_immediate<rotm<16>>);
  set(table, i_rotmah, halves_by_register<rotma<16>>);
  set(table, i_rotmahi, halves_by_immediate<rotma<16>>);

  // Quadword by bits: counts are 3 bits.
  SPU_QUAD(i_shlqbi, shift_bits_left(o.ra, reg_count(o) & 7u, false));
  SPU_QUAD(i_shlqbii, shift_bits_left(o.ra, imm_count(d) & 7u, false));
  SPU_QUAD(i_rotqbi, shift_bits_left(o.ra, reg_count(o) & 7u, true));
  SPU_QUAD(i_rotqbii, shift_bits_left(o.ra, imm_count(d) & 7u, true));
  SPU_QUAD(i_rotqmbi, shift_bits_right(o.ra, (0u - reg_count(o)) & 7u));
  SPU_QUAD(i_rotqmbii, shift_bits_right(o.ra, (0u - imm_count(d)) & 7u));

  // Quadword by bytes. The ..bybi forms take bits 24..28 of the preferred word.
  SPU_QUAD(i_shlqby, shift_bytes_left(o.ra, reg_count(o) & 31u));
  SPU_QUAD(i_shlqbyi, shift_bytes_left(o.ra, imm_count(d) & 31u));
  SPU_QUAD(i_shlqbybi, shift_bytes_left(o.ra, (reg_count(o) >> 3) & 31u));
  SPU_QUAD(i_rotqby, rotate_bytes_left(o.ra, reg_count(o) & 15u));
  SPU_QUAD(i_rotqbyi, rotate_bytes_left(o.ra, imm_count(d) & 15u));
  SPU_QUAD(i_rotqbybi, rotate_bytes_left(o.ra, (reg_count(o) >> 3) & 15u));
  SPU_QUAD(i_rotqmby, shift_bytes_right(o.ra, (0u - reg_count(o)) & 31u));
  SPU_QUAD(i_rotqmbyi, shift_bytes_right(o.ra, (0u - imm_count(d)) & 31u));
  // Negate the extracted field, not the register: they differ when the low 3 bits are not 0.
  SPU_QUAD(i_rotqmbybi, shift_bytes_right(o.ra, (0u - ((reg_count(o) >> 3) & 31u)) & 31u));

  SPU_OP(i_shufb) {
    (void)d;
    r.rt = bytes([&](unsigned i) -> std::uint32_t {
      const std::uint32_t c = o.rc.u8(i);
      if ((c & 0xC0u) == 0x80u) return 0x00;
      if ((c & 0xE0u) == 0xC0u) return 0xFF;
      if ((c & 0xE0u) == 0xE0u) return 0x80;
      const unsigned n = c & 0x1Fu;
      return n < 16 ? o.ra.u8(n) : o.rb.u8(n - 16);
    });
  });

  SPU_QUAD(i_fsmbi, byte_mask(imm_count(d) & 0xFFFFu));
  SPU_QUAD(i_fsmb, byte_mask(o.ra.preferred_u16()));
  SPU_OP(i_fsmh) {
    (void)d;
    const std::uint32_t s = o.ra.preferred_u8();
    r.rt = halves([&](unsigned i) { return lane_bit(s, 8, i) ? 0xFFFFu : 0u; });
  });
  SPU_OP(i_fsm) {
    (void)d;
    const std::uint32_t s = o.ra.preferred_u32() & 0xFu;
    r.rt = words([&](unsigned i) { return lane_bit(s, 4, i) ? 0xFFFFFFFFu : 0u; });
  });

  // Gather the rightmost bit of each element; element 0 becomes the top bit.
  SPU_OP(i_gb) {
    (void)d;
    std::uint32_t s = 0;
    for (unsigned i = 0; i < 4; ++i) s = (s << 1) | (o.ra.u32(i) & 1u);
    r.rt = scalar(s);
  });
  SPU_OP(i_gbh) {
    (void)d;
    std::uint32_t s = 0;
    for (unsigned i = 0; i < 8; ++i) s = (s << 1) | (o.ra.u16(i) & 1u);
    r.rt = scalar(s);
  });
  SPU_OP(i_gbb) {
    (void)d;
    std::uint32_t s = 0;
    for (unsigned i = 0; i < 16; ++i) s = (s << 1) | (o.ra.u8(i) & 1u);
    r.rt = scalar(s);
  });

  set(table, i_cbd, control_d_form<1>);
  set(table, i_chd, control_d_form<2>);
  set(table, i_cwd, control_d_form<4>);
  set(table, i_cdd, control_d_form<8>);
  set(table, i_cbx, control_x_form<1>);
  set(table, i_chx, control_x_form<2>);
  set(table, i_cwx, control_x_form<4>);
  set(table, i_cdx, control_x_form<8>);
}

}  // namespace spu::detail
