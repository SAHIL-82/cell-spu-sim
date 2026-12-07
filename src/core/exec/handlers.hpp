#pragma once

#include <array>
#include <cstdint>

#include "spu/exec.hpp"

namespace spu::detail {

// A handler fills in the result. execute() has already set next_pc to PC + 4
// and, for instructions that write RT, write_rt.
using Handler = void (*)(const DecodedInsn&, const Operands&, const ExecContext&, ExecResult&);
using HandlerTable = std::array<Handler, kOpcodeCount>;

inline void set(HandlerTable& table, Opcode op, Handler handler) {
  table[static_cast<std::size_t>(op)] = handler;
}

void register_integer(HandlerTable& table);
void register_permute(HandlerTable& table);  // shifts, rotates, shuffles, masks, gathers
void register_loadstore(HandlerTable& table);
void register_branch(HandlerTable& table);  // branches, compares-and-halt
void register_control(HandlerTable& table);  // stop, sync, hints, SPRs, channels
void register_float(HandlerTable& table);    // floating point and the FPSCR

// --- lane helpers ------------------------------------------------------------

constexpr std::uint8_t u8_of(std::uint32_t v) { return static_cast<std::uint8_t>(v); }
constexpr std::uint16_t u16_of(std::uint32_t v) { return static_cast<std::uint16_t>(v); }
constexpr std::int32_t s32_of(std::uint32_t v) { return static_cast<std::int32_t>(v); }
constexpr std::int32_t s16_of(std::uint32_t v) { return static_cast<std::int16_t>(u16_of(v)); }
constexpr std::int32_t s8_of(std::uint32_t v) { return static_cast<std::int8_t>(u8_of(v)); }

// f(lane index) gives the result lane.
template <class F>
Vec128 bytes(F f) {
  Vec128 r;
  for (unsigned i = 0; i < 16; ++i) r.set_u8(i, u8_of(f(i)));
  return r;
}
template <class F>
Vec128 halves(F f) {
  Vec128 r;
  for (unsigned i = 0; i < 8; ++i) r.set_u16(i, u16_of(f(i)));
  return r;
}
template <class F>
Vec128 words(F f) {
  Vec128 r;
  for (unsigned i = 0; i < 4; ++i) r.set_u32(i, static_cast<std::uint32_t>(f(i)));
  return r;
}

// A scalar in the preferred slot; the other slots are zero (spec).
inline Vec128 scalar(std::uint32_t value) { return Vec128::from_words(value, 0, 0, 0); }

}  // namespace spu::detail
