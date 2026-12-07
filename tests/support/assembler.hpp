#pragma once

// A minimal assembler over spu::enc: words in order, backward branches and
// hints by address, and an ELF image of the result.
#include <cstdint>
#include <vector>

#include "spu/encoder.hpp"
#include "support/elf_writer.hpp"

namespace spu::test {

inline std::vector<std::uint8_t> be_bytes(const std::vector<std::uint32_t>& words) {
  std::vector<std::uint8_t> out;
  out.reserve(words.size() * 4);
  for (const std::uint32_t w : words)
    for (int shift = 24; shift >= 0; shift -= 8)
      out.push_back(static_cast<std::uint8_t>(w >> shift));
  return out;
}

struct Assembler {
  std::vector<std::uint32_t> words;  // loaded at address 0

  std::uint32_t here() const { return static_cast<std::uint32_t>(4 * words.size()); }
  std::uint32_t emit(std::uint32_t word) {
    const std::uint32_t at = here();
    words.push_back(word);
    return at;
  }
  // Pads with no-ops so that the next instruction is at the even slot.
  void align8() {
    if ((here() & 4u) != 0) emit(enc::rr(Opcode::i_lnop));
  }
  void il(unsigned rt, std::int32_t v) { emit(enc::ri16(Opcode::i_il, rt, v)); }
  void ila(unsigned rt, std::uint32_t v) {
    emit(enc::ri18(Opcode::i_ila, rt, static_cast<std::int32_t>(v)));
  }
  void wrch(unsigned channel, unsigned rt) { emit(enc::rr(Opcode::i_wrch, rt, channel)); }
  void rdch(unsigned rt, unsigned channel) { emit(enc::rr(Opcode::i_rdch, rt, channel)); }
  std::uint32_t offset_to(std::uint32_t target) const {
    return static_cast<std::uint32_t>((static_cast<std::int32_t>(target) -
                                       static_cast<std::int32_t>(here())) / 4);
  }
  std::uint32_t brnz(unsigned rt, std::uint32_t target) {
    return emit(enc::ri16(Opcode::i_brnz, rt, static_cast<std::int32_t>(offset_to(target))));
  }
  // Replaces the word at `at` with a hbrr for the branch and its target.
  void hbrr(std::uint32_t at, std::uint32_t branch, std::uint32_t target) {
    const auto from = [&](std::uint32_t to) {
      return (static_cast<std::int32_t>(to) - static_cast<std::int32_t>(at)) / 4;
    };
    words.at(at / 4) = enc::lbt(Opcode::i_hbrr, from(branch), from(target));
  }
  void stop() { emit(enc::rr(Opcode::i_stop)); }

  std::vector<std::uint8_t> elf(std::vector<TestSegment> data = {}) const {
    data.insert(data.begin(), TestSegment{0, be_bytes(words)});
    return make_elf(0, data);
  }
};

}  // namespace spu::test
