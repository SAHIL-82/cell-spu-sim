// The isolated load and exit functions (spec: CBEA v1.02 chapter 11). Access
// blocking lives with the accesses (mfc/storage.cpp, mfc/engine.cpp, mmio.cpp).
#include <array>

#include "../unit.hpp"
#include "spu/system.hpp"

namespace spu {
namespace {

// Erases everything the isolated program could have left behind, in one step.
void erase(SPEState& spe) {
  const std::array<std::uint8_t, 4096> zeros{};
  spe.ls.set_lslr(kDefaultLslr);
  for (std::uint32_t a = 0; a < kLsSize; a += 4096) spe.ls.write_bytes(a, zeros);
  spe.gpr = {};
  spe.pc = 0;
  spe.srr0 = 0;
  spe.interrupts_enabled = false;
  spe.fpscr = {};
  spe.channels = {};
  spe.events = {};
  spe.decrementer = {};
  spe.mfc = {};
  ++spe.mfc_epoch;
  spe.reservation = {};
}

}  // namespace

void isolation_step(System& system, unsigned index) {
  SPEState& spe = system.spes[index];
  const detail::Tracer trace{system.events, static_cast<std::uint8_t>(index)};
  const IsolationPhase from = spe.isolation;
  const auto finish = [&](IsolationPhase to, std::uint32_t status_value) {
    spe.isolation = to;
    const std::uint32_t old = spe.status;
    spe.status = status_value;
    trace(Component::Iso, EventKind::IsoTransition,
          {static_cast<std::uint64_t>(from), static_cast<std::uint64_t>(to), status_value, 0});
    trace(Component::Iso, EventKind::StatusChange, {old, status_value, 0, 0});
  };

  if (from == IsolationPhase::Loading) {
    // The image address is in the signal notification registers (CBEA 8.7).
    const std::uint64_t ea = (std::uint64_t{spe.channels.signal1.data[0]} << 32) |
                             spe.channels.signal2.data[0];
    std::uint32_t entry = 0;
    if (system.authenticator != nullptr &&
        system.authenticator->load(ea, system.ram, spe.ls, entry)) {
      spe.pc = entry & spe.ls.lslr() & ~3u;
      spe.interrupts_enabled = false;
      spe.channels.signal1 = {};
      spe.channels.signal2 = {};
      finish(IsolationPhase::Isolated, status::kIsolated | status::kRunning);
    } else {
      finish(IsolationPhase::LoadFailed, status::kIsolatedLoadStatus | status::kIsolated);
    }
  } else if (from == IsolationPhase::Exiting) {
    erase(spe);
    finish(IsolationPhase::Normal, 0);
  }
}

}  // namespace spu
