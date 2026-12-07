#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "spu/observer.hpp"
#include "spu/state.hpp"

// Everything outside one SPU core: main storage, the PPE's MMIO view, the MFC
// engines, the decrementer clock and the isolation facility. The functions act
// on a System, a view of state that someone else (Machine) owns. Each *_step
// function is one clock step: nothing here waits or counts down.
namespace spu {

struct SystemConfig {
  std::size_t main_storage_bytes = std::size_t{1} << 20;  // RAM at effective address 0
  // Where the SPEs appear in main storage. Per SPE n, at base + n * 0x80000:
  // Local Store, +0x40000 problem state, +0x60000 privilege 2 (spec: Handbook
  // table 5-2). assumed: the base itself.
  std::uint64_t spe_base = 0x20000000000;
  // assumed: the isolated area is [0, base) and the rest is open. CBEA leaves
  // the size to the implementation.
  std::uint32_t isolation_open_base = 0x3E000;
  // assumed: SPU cycles per decrementer tick (3.2 GHz / 80 MHz timebase).
  std::uint32_t decrementer_period = 40;
};

inline constexpr std::uint64_t kSpeStride = 0x80000;
inline constexpr std::uint64_t kProblemStateOffset = 0x40000;
inline constexpr std::uint64_t kPrivilege2Offset = 0x60000;

// The isolated load function. The hardware key and image format are not
// public, so authentication is supplied by the host.
class IsolationAuthenticator {
 public:
  virtual ~IsolationAuthenticator() = default;
  // Loads the image at image_ea into ls and sets entry. False: load failed.
  virtual bool load(std::uint64_t image_ea, std::span<const std::uint8_t> main_storage,
                    LocalStore& ls, std::uint32_t& entry) = 0;
};

struct System {
  std::span<SPEState> spes;
  std::span<std::uint8_t> ram;
  CycleEventStream* events = nullptr;
  SystemConfig config;
  IsolationAuthenticator* authenticator = nullptr;  // without one, loads fail

  std::uint64_t ls_alias(unsigned spe) const { return config.spe_base + spe * kSpeStride; }
};

// Main storage access by `requester`: an SPE index, or kMachineWide for the PPE
// and I/O. Writes break reservations on the lines they touch. False if the
// range maps to nothing. Accesses to an isolated area by others succeed but
// read zeros and write nothing (assumed).
bool storage_read(System& system, unsigned requester, std::uint64_t ea,
                  std::span<std::uint8_t> out);
bool storage_write(System& system, unsigned requester, std::uint64_t ea,
                   std::span<const std::uint8_t> in);

// 32-bit access to a register (ref: mmio.tsv).
enum class MmioArea : std::uint8_t { Problem, Privilege2 };
std::uint32_t mmio_read(System& system, unsigned spe, MmioArea area, std::uint32_t offset);
void mmio_write(System& system, unsigned spe, MmioArea area, std::uint32_t offset,
                std::uint32_t value);

bool mfc_opcode_valid(std::uint32_t opcode);
// The Local Store access an MFC step made, which takes the SPE's LS port.
struct MfcLsAccess {
  std::uint32_t lsa = 0;
  std::uint32_t bytes = 0;  // 0: the port was not used
  bool write = false;
};

// One MFC step: at most one atomic command, command check, list element or
// packet of up to 128 bytes.
MfcLsAccess mfc_step(System& system, unsigned spe);
// Privileged recovery after a fault: empties both queues and clears the fault.
void mfc_purge(System& system, unsigned spe);

void decrementer_tick(System& system, unsigned spe);
void isolation_step(System& system, unsigned spe);

}  // namespace spu
