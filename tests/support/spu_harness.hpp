#pragma once

// Places one instruction in Local Store and executes it.
#include <array>
#include <cstdint>

#include "spu/encoder.hpp"
#include "spu/exec.hpp"

namespace spu::test {

inline void put_word(SPEState& spe, std::uint32_t address, std::uint32_t word) {
  const std::array<std::uint8_t, 4> b{
      static_cast<std::uint8_t>(word >> 24), static_cast<std::uint8_t>(word >> 16),
      static_cast<std::uint8_t>(word >> 8), static_cast<std::uint8_t>(word)};
  spe.ls.write_bytes(address, b);
}

inline constexpr std::uint32_t kPc = 0x1000;

struct Harness {
  SPEState spe;

  StepResult step(std::uint32_t word, std::uint32_t pc = kPc, const StepOptions& options = {}) {
    spe.pc = pc;
    put_word(spe, pc & spe.ls.lslr(), word);
    spe.status = status::kRunning;
    return step_insn(spe, options);
  }
};

inline Vec128 splat32(std::uint32_t w) { return Vec128::from_words(w, w, w, w); }
inline Vec128 splat16(std::uint32_t h) { return splat32((h << 16) | (h & 0xFFFF)); }
inline Vec128 splat8(std::uint32_t b) { return splat16(((b & 0xFF) << 8) | (b & 0xFF)); }
// Bytes first, first+1, ... in register order.
inline Vec128 ramp(unsigned first) {
  Vec128 v;
  for (unsigned i = 0; i < 16; ++i) v.set_u8(i, static_cast<std::uint8_t>(first + i));
  return v;
}

// Registers used by the one-instruction helpers below.
inline constexpr unsigned kT = 10, kA = 11, kB = 12, kC = 13;

inline Vec128 eval_rr(Opcode op, const Vec128& a, const Vec128& b = {}, const Vec128& t = {}) {
  Harness h;
  h.spe.gpr[kA] = a;
  h.spe.gpr[kB] = b;
  h.spe.gpr[kT] = t;
  h.step(enc::rr(op, kT, kA, kB));
  return h.spe.gpr[kT];
}
inline Vec128 eval_rrr(Opcode op, const Vec128& a, const Vec128& b, const Vec128& c) {
  Harness h;
  h.spe.gpr[kA] = a;
  h.spe.gpr[kB] = b;
  h.spe.gpr[kC] = c;
  h.step(enc::rrr(op, kT, kA, kB, kC));
  return h.spe.gpr[kT];
}
inline Vec128 eval_ri7(Opcode op, const Vec128& a, int imm) {
  Harness h;
  h.spe.gpr[kA] = a;
  h.step(enc::ri7(op, kT, kA, imm));
  return h.spe.gpr[kT];
}
inline Vec128 eval_ri10(Opcode op, const Vec128& a, int imm) {
  Harness h;
  h.spe.gpr[kA] = a;
  h.step(enc::ri10(op, kT, kA, imm));
  return h.spe.gpr[kT];
}
inline Vec128 eval_ri16(Opcode op, int imm, const Vec128& t = {}) {
  Harness h;
  h.spe.gpr[kT] = t;
  h.step(enc::ri16(op, kT, imm));
  return h.spe.gpr[kT];
}

}  // namespace spu::test
