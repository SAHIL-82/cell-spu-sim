#pragma once

#include <cstdint>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace spu::test {

using Row = std::map<std::string, std::string>;

inline std::vector<std::string> split_tabs(const std::string& line) {
  std::vector<std::string> out;
  std::size_t begin = 0;
  for (;;) {
    const std::size_t end = line.find('\t', begin);
    out.push_back(line.substr(begin, end - begin));
    if (end == std::string::npos) return out;
    begin = end + 1;
  }
}

// Reads references/<name>; the first line names the columns.
inline std::vector<Row> read_tsv(const std::string& name) {
  std::ifstream in(std::string(SPU_REFERENCES_DIR) + "/" + name);
  if (!in) throw std::runtime_error("cannot open " + name);
  std::string line;
  std::getline(in, line);
  const auto header = split_tabs(line);
  std::vector<Row> rows;
  while (std::getline(in, line)) {
    const auto cells = split_tabs(line);
    if (cells.size() != header.size()) throw std::runtime_error("bad row in " + name);
    Row row;
    for (std::size_t i = 0; i < header.size(); ++i) row[header[i]] = cells[i];
    rows.push_back(row);
  }
  return rows;
}

// Decimal, or hexadecimal with a 0x prefix.
inline std::uint32_t num(const std::string& s) {
  return static_cast<std::uint32_t>(std::stoul(s, nullptr, s.starts_with("0x") ? 16 : 10));
}

}  // namespace spu::test
