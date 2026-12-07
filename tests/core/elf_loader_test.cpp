#include <gtest/gtest.h>

#include <algorithm>
#include <random>

#include "spu/elf_loader.hpp"
#include "support/elf_writer.hpp"

using spu::ElfError;
using spu::SPEState;
using spu::test::make_elf;
using spu::test::phdr;
using spu::test::put16;
using spu::test::put32;

namespace {

using Image = std::vector<std::uint8_t>;

Image simple() { return make_elf(0x100, {{0x100, {0x40, 0x20, 0x00, 0x7F}}}); }

// The load must fail with `expected` and change nothing.
void expect_rejected(const Image& image, ElfError expected) {
  SPEState spe;
  spe.pc = 0x40;
  const SPEState before = spe;
  EXPECT_EQ(spu::load_elf(image, spe), expected) << spu::to_string(expected);
  EXPECT_TRUE(spe == before) << spu::to_string(expected);
}

}  // namespace

TEST(ElfLoader, LoadsSegmentsZeroFillsAndSetsEntry) {
  SPEState spe;
  const Image dirty(64, 0xAA);
  spe.ls.write_bytes(0x2000, dirty);
  const Image image = make_elf(0x104, {{0x2000, {1, 2, 3}, 32}, {0x100, {9, 8, 7, 6, 5}}});
  ASSERT_EQ(spu::load_elf(image, spe), ElfError::Ok);
  EXPECT_EQ(spe.pc, 0x104u);
  EXPECT_EQ(spe.ls.read_u32(0x100), 0x09080706u);
  EXPECT_EQ(spe.ls.read_u32(0x2000), 0x01020300u);
  EXPECT_EQ(spe.ls.bytes()[0x201F], 0);     // end of .bss
  EXPECT_EQ(spe.ls.bytes()[0x2020], 0xAA);  // outside the segment
}

TEST(ElfLoader, IgnoresOtherSegmentTypesAndEmptyOnes) {
  SPEState spe;
  const Image image =
      make_elf(0, {{0x0, {1, 2, 3, 4}}, {0xFFFF0000, {5}, 0, 4 /* PT_NOTE */}, {0x80, {}}});
  ASSERT_EQ(spu::load_elf(image, spe), ElfError::Ok);
  EXPECT_EQ(spe.ls.read_u32(0), 0x01020304u);
}

TEST(ElfLoader, AcceptsASegmentEndingAtTheTopOfLocalStore) {
  SPEState spe;
  ASSERT_EQ(spu::load_elf(make_elf(0x3FFFC, {{0x3FFFC, {1, 2, 3, 4}}}), spe), ElfError::Ok);
  EXPECT_EQ(spe.ls.read_u32(0x3FFFC), 0x01020304u);
}

TEST(ElfLoader, RejectsBadHeaders) {
  expect_rejected({}, ElfError::TooSmall);
  expect_rejected(Image(51, 0), ElfError::TooSmall);
  const auto patched = [](std::size_t at, std::uint8_t v) {
    Image d = simple();
    d.at(at) = v;
    return d;
  };
  expect_rejected(patched(1, 'F'), ElfError::BadMagic);
  expect_rejected(patched(4, 2), ElfError::NotElf32);
  expect_rejected(patched(5, 1), ElfError::NotBigEndian);
  expect_rejected(patched(6, 0), ElfError::BadVersion);
  expect_rejected(patched(23, 2), ElfError::BadVersion);
  expect_rejected(patched(17, 1), ElfError::NotExecutable);  // ET_REL
  expect_rejected(patched(19, 21), ElfError::WrongMachine);  // PPC64
  expect_rejected(patched(43, 56), ElfError::BadProgramHeaderSize);
}

TEST(ElfLoader, RejectsBadProgramHeaderTable) {
  Image d = simple();
  put16(d, 44, 0);
  expect_rejected(d, ElfError::NoLoadableSegment);
  put16(d, 44, 0xFFFF);
  expect_rejected(d, ElfError::TooManyProgramHeaders);
  put16(d, 44, 4);
  expect_rejected(d, ElfError::ProgramHeadersOutOfBounds);
  d = simple();
  put32(d, 28, 0xFFFFFFF0);  // offset + size would wrap in 32 bits
  expect_rejected(d, ElfError::ProgramHeadersOutOfBounds);
}

TEST(ElfLoader, RejectsBadSegments) {
  Image d = simple();
  put32(d, phdr(0, 20), 3);
  expect_rejected(d, ElfError::FileSizeExceedsMemSize);
  d = simple();
  put32(d, phdr(0, 4), 0xFFFFFFFE);
  expect_rejected(d, ElfError::SegmentDataOutOfBounds);
  d = simple();
  d.pop_back();
  expect_rejected(d, ElfError::SegmentDataOutOfBounds);

  expect_rejected(make_elf(0, {{0x3FFFE, {1, 2, 3, 4}}}), ElfError::SegmentOutsideLocalStore);
  expect_rejected(make_elf(0, {{0xFFFFFFFC, {1, 2, 3, 4}, 8}}),
                  ElfError::SegmentOutsideLocalStore);
  expect_rejected(make_elf(0, {{0, {1}, 0x40001}}), ElfError::SegmentOutsideLocalStore);
  expect_rejected(make_elf(0, {{0, {1, 2}, 0, 6}}), ElfError::NoLoadableSegment);
}

TEST(ElfLoader, RejectsOverlaysAndOverlaps) {
  expect_rejected(make_elf(0, {{0, {1}, 0, 1, 1u << 27}}), ElfError::OverlaySegment);
  expect_rejected(make_elf(0, {{0x100, {1}, 16}, {0x0, {2}, 0x101}}),
                  ElfError::OverlappingSegments);
  SPEState spe;  // touching is not overlapping
  EXPECT_EQ(spu::load_elf(make_elf(0, {{0x10, {1}, 16}, {0x0, {2}, 16}}), spe), ElfError::Ok);
}

// A later bad segment must not leave an earlier good one loaded.
TEST(ElfLoader, IsAllOrNothing) {
  expect_rejected(make_elf(0, {{0, {1, 2, 3, 4}}, {0x3FFFF, {5, 6}}}),
                  ElfError::SegmentOutsideLocalStore);
}

TEST(ElfLoader, RejectsBadEntry) {
  expect_rejected(make_elf(0x102, {{0x100, {1, 2, 3, 4}}}), ElfError::MisalignedEntry);
  expect_rejected(make_elf(0x40000, {{0x100, {1, 2, 3, 4}}}), ElfError::EntryOutsideLocalStore);
}

TEST(ElfLoader, HonoursASmallerLocalStoreLimit) {
  SPEState spe;
  spe.ls.set_lslr(0x0FFF);
  EXPECT_EQ(spu::load_elf(make_elf(0, {{0x1000, {1}}}), spe), ElfError::SegmentOutsideLocalStore);
}

// Memory safety on hostile input; meaningful in the sanitizer build.
TEST(ElfLoader, SurvivesTruncationAndRandomCorruption) {
  const Image good = make_elf(0x100, {{0x100, Image(40, 1), 64}, {0x400, Image(8, 2)}});
  for (std::size_t n = 0; n < good.size(); ++n) {
    const Image cut(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(n));
    SPEState spe;
    EXPECT_NE(spu::load_elf(cut, spe), ElfError::Ok) << n;
  }
  std::mt19937 rng(1);
  SPEState spe;
  for (int round = 0; round < 20000; ++round) {
    Image d = good;
    const auto edits = 1 + rng() % 4;
    for (std::uint32_t e = 0; e < edits; ++e)
      d[rng() % (52 + 64)] = static_cast<std::uint8_t>(rng());
    (void)spu::load_elf(d, spe);
  }
}
