#include <array>

#include "spu/isa.hpp"

namespace spu {
namespace {

struct ModifierForm {
  std::string_view name;
  Opcode base;
  std::uint8_t flags;
};

constexpr ModifierForm kModifierForms[] = {
#define SPU_MODIFIER(name, base, flags) {name, Opcode::base, flags},
#include "spu/isa_tables.inc"
#undef SPU_MODIFIER
};

constexpr std::uint8_t modifier_mask(Opcode op) {
  std::uint8_t mask = 0;
  for (const ModifierForm& f : kModifierForms)
    if (f.base == op) mask = static_cast<std::uint8_t>(mask | f.flags);
  return mask;
}

// Dependency digits, left to right: unused, the field at bits 4..10, RB, RA,
// and the field at bits 25..31. 1 = read, 2 = written, 3 = both.
constexpr InsnInfo make_info(Opcode op, std::string_view mnemonic, Format format,
                             std::uint16_t opcode11, std::uint8_t bits, std::uint8_t pipe,
                             Unit unit, std::int8_t cl, std::int8_t cs, std::int8_t el,
                             std::int8_t es, const char* deps) {
  const auto digit = [deps](int i) { return deps[i] - '0'; };
  const bool rrr = format == Format::RRR;
  const int target = rrr ? digit(1) : digit(4);
  return {mnemonic,
          format,
          opcode11,
          bits,
          pipe,
          unit,
          cl,
          cs,
          el,
          es,
          digit(3) != 0,
          digit(2) != 0,
          rrr && digit(4) != 0,
          (target & 1) != 0,
          (target & 2) != 0,
          modifier_mask(op)};
}

constexpr std::array<InsnInfo, kOpcodeCount> kInsns{{
#define SPU_INSN(id, name, format, opcode11, bits, pipe, unit, cl, cs, el, es, deps)         \
  make_info(Opcode::id, name, Format::format, opcode11, bits, pipe, Unit::unit, cl, cs, el, \
            es, deps),
#include "spu/isa_tables.inc"
#undef SPU_INSN
}};

struct DecodeTable {
  std::array<Opcode, 2048> slot{};
  bool overlap = false;
};

// A k-bit opcode fills 2^(11-k) consecutive slots.
constexpr DecodeTable build_decode_table() {
  DecodeTable table;
  table.slot.fill(Opcode::Invalid);
  for (std::size_t i = 0; i < kOpcodeCount; ++i) {
    const unsigned first = kInsns[i].opcode11;
    const unsigned count = 1u << (11 - kInsns[i].opcode_bits);
    for (unsigned s = first; s < first + count; ++s) {
      if (table.slot[s] != Opcode::Invalid) table.overlap = true;
      table.slot[s] = static_cast<Opcode>(i);
    }
  }
  return table;
}

constexpr DecodeTable kDecode = build_decode_table();
static_assert(!kDecode.overlap, "opcodes.tsv: two instructions claim one decode slot");

constexpr std::int32_t sign_extend(std::uint32_t value, unsigned width) {
  const std::uint32_t sign = 1u << (width - 1);
  return static_cast<std::int32_t>((value ^ sign) - sign);
}

}  // namespace

const InsnInfo& insn_info(Opcode op) { return kInsns[static_cast<std::size_t>(op)]; }

Opcode decode_opcode(std::uint32_t word) { return kDecode.slot[word >> 21]; }

DecodedInsn decode(std::uint32_t word) {
  DecodedInsn d;
  d.raw = word;
  d.op = decode_opcode(word);
  if (d.op == Opcode::Invalid) return d;
  const InsnInfo& info = insn_info(d.op);

  const auto reg = [word](unsigned shift) {
    return static_cast<std::uint8_t>((word >> shift) & 0x7F);
  };
  d.rt = reg(0);
  d.ra = reg(7);
  d.rb = reg(14);
  d.flags = static_cast<std::uint8_t>(reg(14) & info.modifier_mask);

  switch (info.format) {
    case Format::RRR:
      d.rt = reg(21);
      d.rc = reg(0);
      break;
    case Format::RI7:
      d.imm = sign_extend((word >> 14) & 0x7F, 7);
      break;
    case Format::RI8:
      d.imm = static_cast<std::int32_t>((word >> 14) & 0xFF);
      break;
    case Format::RI10:
      d.imm = sign_extend((word >> 14) & 0x3FF, 10);
      break;
    case Format::RI16:
      d.imm = sign_extend((word >> 7) & 0xFFFF, 16);
      break;
    case Format::RI18:
      d.imm = static_cast<std::int32_t>((word >> 7) & 0x3FFFF);
      break;
    case Format::LBT:  // ROH bits 7..8, I16 bits 9..24, ROL bits 25..31
      d.imm = sign_extend((word >> 7) & 0xFFFF, 16);
      d.hint_offset = sign_extend((((word >> 23) & 3u) << 7) | (word & 0x7F), 9);
      break;
    case Format::LBTI:  // ROH bits 16..17, ROL bits 25..31
      d.hint_offset = sign_extend((((word >> 14) & 3u) << 7) | (word & 0x7F), 9);
      break;
    case Format::RR:
      if (d.op == Opcode::i_stop) d.imm = static_cast<std::int32_t>(word & 0x3FFF);
      break;
  }
  return d;
}

}  // namespace spu
