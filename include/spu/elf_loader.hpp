#pragma once

#include <cstdint>
#include <span>
#include <string_view>

#include "spu/observer.hpp"
#include "spu/state.hpp"

namespace spu {

inline constexpr std::uint16_t kElfMachineSpu = 23;         // ref: EM_SPU
inline constexpr std::uint32_t kElfSegmentOverlay = 1u << 27;  // ref: PF_OVERLAY

enum class ElfError : std::uint8_t {
  Ok,
  TooSmall,
  BadMagic,
  NotElf32,
  NotBigEndian,
  BadVersion,
  NotExecutable,
  WrongMachine,
  BadProgramHeaderSize,
  TooManyProgramHeaders,
  ProgramHeadersOutOfBounds,
  NoLoadableSegment,
  FileSizeExceedsMemSize,
  SegmentDataOutOfBounds,
  SegmentOutsideLocalStore,
  OverlaySegment,
  OverlappingSegments,
  MisalignedEntry,
  EntryOutsideLocalStore,
  Isolated,  // Machine only: the SPE's Local Store is closed to the host
};

std::string_view to_string(ElfError error);

// Loads a standalone SPU executable (ELF32, big-endian): copies each PT_LOAD
// segment to its virtual address, zero-fills the rest of its memory size, and
// sets the PC to the entry point. Segments must lie within the Local Store
// limit; they are never wrapped. The whole image is checked first, so on error
// the state is unchanged. Nothing else in the state is touched.
ElfError load_elf(std::span<const std::uint8_t> image, SPEState& spe,
                  CycleEventStream* events = nullptr, std::uint8_t spe_id = 0);

}  // namespace spu
