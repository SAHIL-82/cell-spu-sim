#pragma once

// Builds minimal SPU ELF32 images for tests. Field offsets follow the System V
// gABI and are written here independently of the loader.
#include <cstddef>
#include <cstdint>
#include <vector>

namespace spu::test {

inline void put16(std::vector<std::uint8_t>& d, std::size_t at, std::uint32_t v) {
  d.at(at) = static_cast<std::uint8_t>(v >> 8);
  d.at(at + 1) = static_cast<std::uint8_t>(v);
}

inline void put32(std::vector<std::uint8_t>& d, std::size_t at, std::uint32_t v) {
  put16(d, at, v >> 16);
  put16(d, at + 2, v & 0xFFFF);
}

struct TestSegment {
  std::uint32_t vaddr = 0;
  std::vector<std::uint8_t> data;
  std::uint32_t memsz = 0;  // 0 means data.size()
  std::uint32_t type = 1;   // PT_LOAD
  std::uint32_t flags = 5;
};

// Offset of program header i, and of a field within it.
inline std::size_t phdr(std::size_t i, std::size_t field = 0) { return 52 + 32 * i + field; }

inline std::vector<std::uint8_t> make_elf(std::uint32_t entry,
                                          const std::vector<TestSegment>& segments) {
  std::vector<std::uint8_t> d(52 + 32 * segments.size());
  d[0] = 0x7F;
  d[1] = 'E';
  d[2] = 'L';
  d[3] = 'F';
  d[4] = 1;           // ELFCLASS32
  d[5] = 2;           // ELFDATA2MSB
  d[6] = 1;           // EV_CURRENT
  put16(d, 16, 2);    // ET_EXEC
  put16(d, 18, 23);   // EM_SPU
  put32(d, 20, 1);    // e_version
  put32(d, 24, entry);
  put32(d, 28, 52);   // e_phoff
  put16(d, 40, 52);   // e_ehsize
  put16(d, 42, 32);   // e_phentsize
  put16(d, 44, static_cast<std::uint32_t>(segments.size()));
  for (std::size_t i = 0; i < segments.size(); ++i) {
    const TestSegment& s = segments[i];
    const auto filesz = static_cast<std::uint32_t>(s.data.size());
    put32(d, phdr(i, 0), s.type);
    put32(d, phdr(i, 4), static_cast<std::uint32_t>(d.size()));
    put32(d, phdr(i, 8), s.vaddr);
    put32(d, phdr(i, 12), s.vaddr);
    put32(d, phdr(i, 16), filesz);
    put32(d, phdr(i, 20), s.memsz != 0 ? s.memsz : filesz);
    put32(d, phdr(i, 24), s.flags);
    d.insert(d.end(), s.data.begin(), s.data.end());
  }
  return d;
}

}  // namespace spu::test
