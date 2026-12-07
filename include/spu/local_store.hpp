#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "spu/types.hpp"

namespace spu {

inline constexpr std::uint32_t kLsSize = 256 * 1024;       // spec
inline constexpr std::uint32_t kDefaultLslr = kLsSize - 1;  // spec: 0x3FFFF
inline constexpr std::uint32_t kLsLineBytes = 128;          // spec: DMA and fetch width

// The Local Store array and its limit register. This is storage only: when an
// access happens, and what it costs, belongs to the timing layer.
class LocalStore {
 public:
  LocalStore() : bytes_(kLsSize) {}

  std::uint32_t lslr() const { return lslr_; }
  // Bits above the physical array are dropped, so no value can index past it.
  void set_lslr(std::uint32_t value) { lslr_ = value & kDefaultLslr; }

  // Load/store addressing (spec): the low four bits are ignored.
  std::uint32_t quad_address(std::uint32_t ea) const { return ea & ~0xFu & lslr_; }

  Vec128 read_quad(std::uint32_t ea) const;
  void write_quad(std::uint32_t ea, const Vec128& value);

  // Big-endian word at the 4-byte aligned address (instruction fetch).
  std::uint32_t read_u32(std::uint32_t address) const;

  // Byte ranges. Each byte address is masked by LSLR, so a range wraps.
  void read_bytes(std::uint32_t address, std::span<std::uint8_t> out) const;
  void write_bytes(std::uint32_t address, std::span<const std::uint8_t> in);

  std::span<const std::uint8_t> bytes() const { return bytes_; }

  friend bool operator==(const LocalStore&, const LocalStore&) = default;

 private:
  std::vector<std::uint8_t> bytes_;
  std::uint32_t lslr_ = kDefaultLslr;
};

// --- Physical array addressing, for Local Store timing -----------------------
//
// spec: four 64 KB banks of 32 sub-arrays; the upper 3 address bits select 1/8
// partial activation; a quadword access activates 4 sub-arrays and a 128-byte
// access activates 16.
// assumed: which sub-arrays those are. Banks hold consecutive 64 KB ranges,
// each 1/8 partition is 16 consecutive sub-arrays, and address bits 4..5 (from
// the LSB) pick the group of 4 for a quadword.
inline constexpr unsigned kLsBanks = 4;
inline constexpr unsigned kLsSubArraysPerBank = 32;

struct SubArrayRange {
  std::uint8_t first;  // 0..127
  std::uint8_t count;  // 4 or 16
  friend bool operator==(const SubArrayRange&, const SubArrayRange&) = default;
};

// `address` must already be masked by LSLR; higher bits are ignored.
constexpr unsigned ls_bank(std::uint32_t address) { return (address & kDefaultLslr) >> 16; }

constexpr SubArrayRange ls_quad_subarrays(std::uint32_t address) {
  const std::uint32_t a = address & kDefaultLslr;
  return {static_cast<std::uint8_t>((a >> 15) * 16 + ((a >> 4) & 3u) * 4), 4};
}

constexpr SubArrayRange ls_line_subarrays(std::uint32_t address) {
  const std::uint32_t a = address & kDefaultLslr;
  return {static_cast<std::uint8_t>((a >> 15) * 16), 16};
}

}  // namespace spu
