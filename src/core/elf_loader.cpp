#include "spu/elf_loader.hpp"

#include <algorithm>
#include <vector>

namespace spu {
namespace {

// ELF32 layout (System V gABI).
constexpr std::size_t kHeaderSize = 52;
constexpr std::size_t kProgramHeaderSize = 32;
constexpr std::uint16_t kTypeExec = 2;
constexpr std::uint32_t kPtLoad = 1;
constexpr std::uint16_t kPnXnum = 0xFFFF;  // real count held in a section header

std::uint16_t be16(std::span<const std::uint8_t> d, std::size_t at) {
  return static_cast<std::uint16_t>((d[at] << 8) | d[at + 1]);
}

std::uint32_t be32(std::span<const std::uint8_t> d, std::size_t at) {
  return (std::uint32_t{be16(d, at)} << 16) | be16(d, at + 2);
}

struct Segment {
  std::uint32_t offset, vaddr, filesz, memsz, index;
};

// Fills `segments` (non-empty PT_LOAD entries, in header order) and `entry`.
ElfError parse(std::span<const std::uint8_t> d, std::uint64_t ls_limit,
               std::vector<Segment>& segments, std::uint32_t& entry) {
  if (d.size() < kHeaderSize) return ElfError::TooSmall;
  if (d[0] != 0x7F || d[1] != 'E' || d[2] != 'L' || d[3] != 'F') return ElfError::BadMagic;
  if (d[4] != 1) return ElfError::NotElf32;
  if (d[5] != 2) return ElfError::NotBigEndian;
  if (d[6] != 1 || be32(d, 20) != 1) return ElfError::BadVersion;
  if (be16(d, 16) != kTypeExec) return ElfError::NotExecutable;
  if (be16(d, 18) != kElfMachineSpu) return ElfError::WrongMachine;

  entry = be32(d, 24);
  const std::uint32_t phoff = be32(d, 28);
  const std::uint16_t phentsize = be16(d, 42);
  const std::uint16_t phnum = be16(d, 44);
  if (phnum == 0) return ElfError::NoLoadableSegment;
  if (phnum == kPnXnum) return ElfError::TooManyProgramHeaders;
  if (phentsize != kProgramHeaderSize) return ElfError::BadProgramHeaderSize;
  // 64-bit arithmetic: 32-bit offsets and sizes from the file must not wrap.
  if (std::uint64_t{phoff} + std::uint64_t{phnum} * kProgramHeaderSize > d.size())
    return ElfError::ProgramHeadersOutOfBounds;

  for (std::uint32_t i = 0; i < phnum; ++i) {
    const std::size_t at = phoff + std::size_t{i} * kProgramHeaderSize;
    if (be32(d, at) != kPtLoad) continue;
    const Segment s{be32(d, at + 4), be32(d, at + 8), be32(d, at + 16), be32(d, at + 20), i};
    if ((be32(d, at + 24) & kElfSegmentOverlay) != 0) return ElfError::OverlaySegment;
    if (s.filesz > s.memsz) return ElfError::FileSizeExceedsMemSize;
    if (s.memsz == 0) continue;
    if (std::uint64_t{s.offset} + s.filesz > d.size()) return ElfError::SegmentDataOutOfBounds;
    if (std::uint64_t{s.vaddr} + s.memsz > ls_limit) return ElfError::SegmentOutsideLocalStore;
    segments.push_back(s);
  }
  if (segments.empty()) return ElfError::NoLoadableSegment;

  std::vector<Segment> by_address = segments;
  std::sort(by_address.begin(), by_address.end(),
            [](const Segment& a, const Segment& b) { return a.vaddr < b.vaddr; });
  for (std::size_t i = 1; i < by_address.size(); ++i) {
    if (by_address[i - 1].vaddr + by_address[i - 1].memsz > by_address[i].vaddr)
      return ElfError::OverlappingSegments;
  }

  if (entry % 4 != 0) return ElfError::MisalignedEntry;
  if (entry >= ls_limit) return ElfError::EntryOutsideLocalStore;
  return ElfError::Ok;
}

}  // namespace

std::string_view to_string(ElfError error) {
  switch (error) {
    case ElfError::Ok: return "ok";
    case ElfError::TooSmall: return "file is shorter than an ELF header";
    case ElfError::BadMagic: return "not an ELF file";
    case ElfError::NotElf32: return "not a 32-bit ELF";
    case ElfError::NotBigEndian: return "not big-endian";
    case ElfError::BadVersion: return "unknown ELF version";
    case ElfError::NotExecutable: return "not an executable (ET_EXEC)";
    case ElfError::WrongMachine: return "machine is not SPU (EM_SPU)";
    case ElfError::BadProgramHeaderSize: return "unexpected program header size";
    case ElfError::TooManyProgramHeaders: return "extended program header count is unsupported";
    case ElfError::ProgramHeadersOutOfBounds: return "program headers extend past the file";
    case ElfError::NoLoadableSegment: return "no loadable segment";
    case ElfError::FileSizeExceedsMemSize: return "segment file size exceeds memory size";
    case ElfError::SegmentDataOutOfBounds: return "segment data extends past the file";
    case ElfError::SegmentOutsideLocalStore: return "segment does not fit in Local Store";
    case ElfError::OverlaySegment: return "overlay segments are unsupported";
    case ElfError::OverlappingSegments: return "loadable segments overlap";
    case ElfError::MisalignedEntry: return "entry point is not 4-byte aligned";
    case ElfError::EntryOutsideLocalStore: return "entry point is outside Local Store";
    case ElfError::Isolated: return "the SPE is isolated";
  }
  return "unknown error";
}

ElfError load_elf(std::span<const std::uint8_t> image, SPEState& spe, CycleEventStream* events,
                  std::uint8_t spe_id) {
  std::vector<Segment> segments;
  std::uint32_t entry = 0;
  const ElfError error = parse(image, std::uint64_t{spe.ls.lslr()} + 1, segments, entry);
  if (error != ElfError::Ok) return error;

  const bool observed = events != nullptr && events->enabled();
  CycleEvent event;
  event.spe = spe_id;
  event.comp = Component::Loader;

  for (const Segment& s : segments) {
    spe.ls.write_bytes(s.vaddr, image.subspan(s.offset, s.filesz));
    const std::vector<std::uint8_t> zeros(s.memsz - s.filesz);
    spe.ls.write_bytes(s.vaddr + s.filesz, zeros);
    if (observed) {
      event.kind = EventKind::SegmentLoad;
      event.args = {s.vaddr, s.filesz, s.memsz, s.index};
      events->emit(event);
    }
  }

  const std::uint32_t old_pc = spe.pc;
  spe.pc = entry;
  if (observed) {
    event.kind = EventKind::PcSet;
    event.pc = entry;
    event.args = {old_pc, entry, 0, 0};
    events->emit(event);
  }
  return ElfError::Ok;
}

}  // namespace spu
