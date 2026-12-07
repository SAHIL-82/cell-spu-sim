#pragma once

#include <array>
#include <cassert>
#include <cstdint>

namespace spu {

inline constexpr unsigned kNumGprs = 128;  // spec
inline constexpr unsigned kMaxSpes = 8;    // spec

enum class Profile : std::uint8_t { Cell, CellEdp };

// A 128-bit register or quadword. b[0] is the most significant byte (spec), so
// the layout is the same on every host. Lanes are assembled with shifts: no
// type punning and no dependence on host byte order.
//
// Lane and bit indices count from the most significant end. An out-of-range
// index is a programming error: it asserts, and wraps in release builds.
struct Vec128 {
  alignas(16) std::array<std::uint8_t, 16> b{};

  constexpr std::uint8_t u8(unsigned i) const { return b[lane(i, 16)]; }
  constexpr std::uint16_t u16(unsigned i) const {
    return static_cast<std::uint16_t>(load(lane(i, 8) * 2, 2));
  }
  constexpr std::uint32_t u32(unsigned i) const {
    return static_cast<std::uint32_t>(load(lane(i, 4) * 4, 4));
  }
  constexpr std::uint64_t u64(unsigned i) const { return load(lane(i, 2) * 8, 8); }

  constexpr void set_u8(unsigned i, std::uint8_t v) { b[lane(i, 16)] = v; }
  constexpr void set_u16(unsigned i, std::uint16_t v) { store(lane(i, 8) * 2, 2, v); }
  constexpr void set_u32(unsigned i, std::uint32_t v) { store(lane(i, 4) * 4, 4, v); }
  constexpr void set_u64(unsigned i, std::uint64_t v) { store(lane(i, 2) * 8, 8, v); }

  // MSB-0: bit 0 is the most significant bit of byte 0.
  constexpr bool bit(unsigned i) const {
    const unsigned n = lane(i, 128);
    return ((b[n / 8] >> (7 - n % 8)) & 1u) != 0;
  }
  constexpr void set_bit(unsigned i, bool v) {
    const unsigned n = lane(i, 128);
    const auto mask = static_cast<std::uint8_t>(0x80u >> (n % 8));
    b[n / 8] = static_cast<std::uint8_t>(v ? (b[n / 8] | mask) : (b[n / 8] & ~mask));
  }

  // Preferred scalar slots (spec): byte 3, halfword 1, word 0.
  constexpr std::uint8_t preferred_u8() const { return u8(3); }
  constexpr std::uint16_t preferred_u16() const { return u16(1); }
  constexpr std::uint32_t preferred_u32() const { return u32(0); }

  static constexpr Vec128 from_words(std::uint32_t w0, std::uint32_t w1, std::uint32_t w2,
                                     std::uint32_t w3) {
    Vec128 v;
    v.set_u32(0, w0);
    v.set_u32(1, w1);
    v.set_u32(2, w2);
    v.set_u32(3, w3);
    return v;
  }

  friend constexpr bool operator==(const Vec128&, const Vec128&) = default;

 private:
  static constexpr unsigned lane(unsigned i, unsigned count) {
    assert(i < count);
    return i % count;
  }
  constexpr std::uint64_t load(unsigned first, unsigned size) const {
    std::uint64_t v = 0;
    for (unsigned k = 0; k < size; ++k) v = (v << 8) | b[first + k];
    return v;
  }
  constexpr void store(unsigned first, unsigned size, std::uint64_t v) {
    for (unsigned k = 0; k < size; ++k)
      b[first + k] = static_cast<std::uint8_t>(v >> (8 * (size - 1 - k)));
  }
};

}  // namespace spu
