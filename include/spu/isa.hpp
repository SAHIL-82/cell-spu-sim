#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "spu/local_store.hpp"

// The instruction set: one table generated from references/*.tsv, and the
// decoder and disassembler derived from it.
namespace spu {

enum class Opcode : std::uint16_t {
#define SPU_INSN(id, ...) id,
#include "spu/isa_tables.inc"
#undef SPU_INSN
  Invalid
};

inline constexpr std::size_t kOpcodeCount = static_cast<std::size_t>(Opcode::Invalid);

enum class Format : std::uint8_t { RRR, RI18, RI10, RI16, RI8, RR, RI7, LBT, LBTI };

// ref: the binutils unit class (opcodes.tsv).
enum class Unit : std::uint8_t { BR, FP6, FP7, FPD, FX2, FX3, FXB, LNOP, LS, NOP, SHUF, SPR };

inline constexpr std::int8_t kLatencyNone = -1;         // N/A: produces no result
inline constexpr std::int8_t kLatencyUnsupported = -2;  // N/S on this profile

struct InsnInfo {
  std::string_view mnemonic;
  Format format;
  std::uint16_t opcode11;    // opcode left-aligned to 11 bits
  std::uint8_t opcode_bits;  // 4..11
  std::uint8_t pipe;         // 0 even, 1 odd (ref)
  Unit unit;
  std::int8_t cell_latency, cell_stall, edp_latency, edp_stall;  // ref
  // Register operands (ref: the binutils dependency digits).
  bool reads_ra, reads_rb, reads_rc, reads_rt, writes_rt;
  // Feature bits this instruction defines, as in modifier_forms.tsv.
  std::uint8_t modifier_mask;
};

// `op` must not be Invalid.
const InsnInfo& insn_info(Opcode op);

// Feature bits, at instruction bits 11..13 (MSB-0).
inline constexpr std::uint8_t kFlagP = 0x40;  // hbr: inline prefetch
inline constexpr std::uint8_t kFlagC = 0x40;  // sync: channel synchronization
inline constexpr std::uint8_t kFlagD = 0x20;  // disable interrupts
inline constexpr std::uint8_t kFlagE = 0x10;  // enable interrupts

struct DecodedInsn {
  std::uint32_t raw = 0;
  Opcode op = Opcode::Invalid;
  std::uint8_t rt = 0;     // RRR: bits 4..10; otherwise bits 25..31 (spec)
  std::uint8_t ra = 0;     // bits 18..24; also the channel or SPR number
  std::uint8_t rb = 0;     // bits 11..17
  std::uint8_t rc = 0;     // RRR only: bits 25..31
  std::uint8_t flags = 0;  // kFlag* that this instruction defines
  // RI7, RI10, RI16, LBT: sign-extended. RI8, RI18: zero-extended.
  // stop: the 14-bit signal type. Never pre-scaled.
  std::int32_t imm = 0;
  // Hints only: signed word offset from the hint to the branch (RO).
  std::int32_t hint_offset = 0;

  friend bool operator==(const DecodedInsn&, const DecodedInsn&) = default;
};

// O(1): indexes a 2,048-entry table with the top 11 bits.
Opcode decode_opcode(std::uint32_t word);
DecodedInsn decode(std::uint32_t word);

enum class AliasStyle : std::uint8_t {
  Preferred,  // as binutils: `ori rt,ra,0` prints as `lr`, nothing else changes
  Canonical,  // table mnemonics only
  All         // also bif, bit, bihf, biht and syscall for the opcodes they share
};

// `pc` resolves relative addresses, which print as Local Store addresses.
std::string disassemble(std::uint32_t word, std::uint32_t pc = 0,
                        std::uint32_t lslr = kDefaultLslr,
                        AliasStyle style = AliasStyle::Preferred);

}  // namespace spu
