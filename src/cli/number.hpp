#pragma once

#include <charconv>
#include <cstdint>
#include <optional>
#include <string_view>

namespace spu::cli {

// Decimal, or hexadecimal with 0x. Empty unless the whole text is a number.
inline std::optional<std::uint64_t> number(std::string_view text) {
  int base = 10;
  if (text.starts_with("0x") || text.starts_with("0X")) {
    base = 16;
    text.remove_prefix(2);
  }
  std::uint64_t v = 0;
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), v, base);
  if (text.empty() || error != std::errc{} || end != text.data() + text.size())
    return std::nullopt;
  return v;
}

}  // namespace spu::cli
