#pragma once

#include <cstdint>

#include "spu/isa.hpp"

// Builds instruction words from the same table the decoder uses. Operands are
// truncated to their field widths. Used to write test programs without an SPU
// toolchain.
namespace spu::enc {

inline std::uint32_t opcode_word(Opcode op) {
  return static_cast<std::uint32_t>(insn_info(op).opcode11) << 21;
}
constexpr std::uint32_t field(std::int64_t value, unsigned width, unsigned shift) {
  return (static_cast<std::uint32_t>(value) & ((1u << width) - 1u)) << shift;
}

inline std::uint32_t rr(Opcode op, unsigned rt = 0, unsigned ra = 0, unsigned rb = 0) {
  return opcode_word(op) | field(rb, 7, 14) | field(ra, 7, 7) | field(rt, 7, 0);
}
inline std::uint32_t rrr(Opcode op, unsigned rt, unsigned ra, unsigned rb, unsigned rc) {
  return opcode_word(op) | field(rt, 7, 21) | field(rb, 7, 14) | field(ra, 7, 7) |
         field(rc, 7, 0);
}
inline std::uint32_t ri7(Opcode op, unsigned rt, unsigned ra, std::int32_t i7) {
  return opcode_word(op) | field(i7, 7, 14) | field(ra, 7, 7) | field(rt, 7, 0);
}
inline std::uint32_t ri8(Opcode op, unsigned rt, unsigned ra, std::int32_t i8) {
  return opcode_word(op) | field(i8, 8, 14) | field(ra, 7, 7) | field(rt, 7, 0);
}
inline std::uint32_t ri10(Opcode op, unsigned rt, unsigned ra, std::int32_t i10) {
  return opcode_word(op) | field(i10, 10, 14) | field(ra, 7, 7) | field(rt, 7, 0);
}
inline std::uint32_t ri16(Opcode op, unsigned rt, std::int32_t i16) {
  return opcode_word(op) | field(i16, 16, 7) | field(rt, 7, 0);
}
inline std::uint32_t ri18(Opcode op, unsigned rt, std::int32_t i18) {
  return opcode_word(op) | field(i18, 18, 7) | field(rt, 7, 0);
}
// hbra, hbrr: `ro` is the word offset to the hinted branch.
inline std::uint32_t lbt(Opcode op, std::int32_t ro, std::int32_t i16) {
  return opcode_word(op) | field(ro >> 7, 2, 23) | field(i16, 16, 7) | field(ro, 7, 0);
}
inline std::uint32_t lbti(Opcode op, std::int32_t ro, unsigned ra) {
  return opcode_word(op) | field(ro >> 7, 2, 14) | field(ra, 7, 7) | field(ro, 7, 0);
}
inline std::uint32_t with_flags(std::uint32_t word, std::uint8_t flags) {
  return word | field(flags, 7, 14);
}

}  // namespace spu::enc
