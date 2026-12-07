#include <cstdio>

#include "spu/isa.hpp"

namespace spu {
namespace {

struct Alias {
  std::string_view name;
  Opcode canonical;
};
constexpr Alias kAliases[] = {
#define SPU_ALIAS(name, canonical) {name, Opcode::canonical},
#include "spu/isa_tables.inc"
#undef SPU_ALIAS
};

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

std::string reg(unsigned n) { return "$" + std::to_string(n); }
std::string num(std::int64_t v) { return std::to_string(v); }

std::string address(std::uint32_t a) {
  char buf[16];
  std::snprintf(buf, sizeof buf, "0x%05x", static_cast<unsigned>(a));
  return buf;
}

// `base` plus the suffix for `flags`, preferring the name in modifier_forms.
std::string mnemonic(std::string_view base, Opcode op, std::uint8_t flags) {
  if (flags == 0) return std::string(base);
  for (const ModifierForm& f : kModifierForms)
    if (f.base == op && f.flags == flags && f.name.starts_with(base)) return std::string(f.name);
  std::string out(base);  // D and E together: undefined, but still shown
  if ((flags & kFlagD) != 0) out += 'd';
  if ((flags & kFlagE) != 0) out += 'e';
  return out;
}

std::string join(const std::string& name, std::initializer_list<std::string> operands) {
  std::string out = name;
  char separator = ' ';
  for (const std::string& operand : operands) {
    if (operand.empty()) continue;
    out += separator;
    out += operand;
    separator = ',';
  }
  return out;
}

}  // namespace

std::string disassemble(std::uint32_t word, std::uint32_t pc, std::uint32_t lslr,
                        AliasStyle style) {
  const DecodedInsn d = decode(word);
  if (d.op == Opcode::Invalid) {
    char buf[24];
    std::snprintf(buf, sizeof buf, ".long 0x%08x", static_cast<unsigned>(word));
    return buf;
  }
  const InsnInfo& info = insn_info(d.op);

  std::string_view base = info.mnemonic;
  if (style == AliasStyle::All) {
    for (const Alias& a : kAliases)
      if (a.canonical == d.op && a.name != "lr") base = a.name;
  }
  const std::string name = mnemonic(base, d.op, d.flags);

  const auto imm = static_cast<std::uint32_t>(d.imm);
  const std::string rt = reg(d.rt);
  const std::string ra = reg(d.ra);

  // Operand forms that the format alone does not determine.
  using enum Opcode;
  switch (d.op) {
    case i_lqd:
    case i_stqd:
      return join(name, {rt, num(d.imm * 16) + "(" + ra + ")"});
    case i_cbd:
    case i_chd:
    case i_cwd:
    case i_cdd:
      return join(name, {rt, num(d.imm) + "(" + ra + ")"});
    case i_lqa:
    case i_stqa:
    case i_brasl:
      return join(name, {rt, address((imm << 2) & lslr)});
    case i_bra:
      return join(name, {address((imm << 2) & lslr)});
    case i_lqr:
    case i_stqr:
    case i_brsl:
    case i_brz:
    case i_brnz:
    case i_brhz:
    case i_brhnz:
      return join(name, {rt, address((pc + (imm << 2)) & lslr)});
    case i_br:
      return join(name, {address((pc + (imm << 2)) & lslr)});
    case i_hbra:
    case i_hbrr: {
      const std::uint32_t branch =
          (pc + (static_cast<std::uint32_t>(d.hint_offset) << 2)) & lslr;
      const std::uint32_t target = ((d.op == i_hbrr ? pc : 0u) + (imm << 2)) & lslr;
      return join(name, {address(branch), address(target)});
    }
    case i_hbr:
      if ((d.flags & kFlagP) != 0) return name;  // hbrp hints no branch
      return join(name,
                  {address((pc + (static_cast<std::uint32_t>(d.hint_offset) << 2)) & lslr), ra});
    // csflt, cuflt, cflts, cfltu take a scale factor biased into I8 (ref: binutils).
    case i_cflts:
    case i_cfltu:
      return join(name, {rt, ra, num(173 - d.imm)});
    case i_csflt:
    case i_cuflt:
      return join(name, {rt, ra, num(155 - d.imm)});
    case i_dftsv:
      return join(name, {rt, ra, num(static_cast<std::int64_t>(imm & 0x7F))});
    case i_stop:
      return join(name, {num(d.imm)});
    case i_nop:
      return join(name, {d.rt != 0 ? rt : std::string()});
    case i_iret:
      return join(name, {d.ra != 0 ? ra : std::string()});
    case i_rdch:
    case i_rchcnt:
      return join(name, {rt, "$ch" + num(d.ra)});
    case i_wrch:
      return join(name, {"$ch" + num(d.ra), rt});
    case i_mfspr:
      return join(name, {rt, "$sp" + num(d.ra)});
    case i_mtspr:
      return join(name, {"$sp" + num(d.ra), rt});
    case i_ori:
      if (style != AliasStyle::Canonical && d.imm == 0) return join("lr", {rt, ra});
      break;
    default:
      break;
  }

  const std::string target = (info.writes_rt || info.reads_rt) ? rt : std::string();
  const std::string a = info.reads_ra ? ra : std::string();
  switch (info.format) {
    case Format::RRR:
      return join(name, {rt, ra, reg(d.rb), reg(d.rc)});
    case Format::RR:
      return join(name, {target, a, info.reads_rb ? reg(d.rb) : std::string()});
    case Format::RI16:
      // il is signed; ilh, ilhu, iohl and fsmbi are bit patterns.
      return join(name, {target, num(d.op == i_il ? d.imm
                                                  : static_cast<std::int32_t>(imm & 0xFFFF))});
    case Format::RI18:
      return join(name, {target, num(d.imm)});
    default:  // RI7, RI10
      return join(name, {target, a, num(d.imm)});
  }
}

}  // namespace spu
