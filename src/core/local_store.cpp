#include "spu/local_store.hpp"

namespace spu {

// Quadword and word addresses are aligned and at most kLsSize - size, so the
// accesses below need no per-byte masking.
Vec128 LocalStore::read_quad(std::uint32_t ea) const {
  const std::uint32_t base = quad_address(ea);
  Vec128 v;
  for (std::uint32_t i = 0; i < 16; ++i) v.b[i] = bytes_[base + i];
  return v;
}

void LocalStore::write_quad(std::uint32_t ea, const Vec128& value) {
  const std::uint32_t base = quad_address(ea);
  for (std::uint32_t i = 0; i < 16; ++i) bytes_[base + i] = value.b[i];
}

std::uint32_t LocalStore::read_u32(std::uint32_t address) const {
  const std::uint32_t base = address & ~3u & lslr_;
  std::uint32_t v = 0;
  for (std::uint32_t i = 0; i < 4; ++i) v = (v << 8) | bytes_[base + i];
  return v;
}

void LocalStore::read_bytes(std::uint32_t address, std::span<std::uint8_t> out) const {
  for (std::uint8_t& byte : out) byte = bytes_[address++ & lslr_];
}

void LocalStore::write_bytes(std::uint32_t address, std::span<const std::uint8_t> in) {
  for (const std::uint8_t byte : in) bytes_[address++ & lslr_] = byte;
}

}  // namespace spu
