#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "spu/elf_loader.hpp"
#include "spu/exec.hpp"
#include "spu/observer.hpp"
#include "spu/state.hpp"

namespace spu {

struct MachineConfig {
  Profile profile = Profile::Cell;
  unsigned spe_count = 1;  // 1..kMaxSpes
};

// A copy of everything in the machine between two cycles. Pipeline latches,
// queues and rings are added here by the phases that introduce them.
struct CycleSnapshot {
  std::uint64_t cycle = 0;  // cycles completed
  Profile profile = Profile::Cell;
  std::vector<SPEState> spes;

  friend bool operator==(const CycleSnapshot&, const CycleSnapshot&) = default;
};

// Owns the SPEs and the single central clock. Part of spu_timing.
class Machine {
 public:
  // Empty if spe_count is out of range.
  static std::optional<Machine> create(const MachineConfig& config);

  Machine(Machine&&) = default;
  Machine& operator=(Machine&&) = default;

  Profile profile() const { return profile_; }
  unsigned spe_count() const { return static_cast<unsigned>(spes_.size()); }
  std::uint64_t cycle() const { return cycle_; }  // cycles completed

  // Throw std::out_of_range for a bad index (host API, not the cycle path).
  SPEState& spe(unsigned index) { return spes_.at(index); }
  const SPEState& spe(unsigned index) const { return spes_.at(index); }

  bool add_observer(CycleObserver& observer) { return events_.add_observer(observer); }

  ElfError load_elf(unsigned spe_index, std::span<const std::uint8_t> image);

  // Functional mode: executes whole instructions without advancing the clock.
  void start(unsigned spe_index);
  StepResult step_insn(unsigned spe_index);

  // Advances the clock by one SPU cycle. No components are attached to the
  // clock yet, so nothing else changes.
  void step_cycle();

  CycleSnapshot snapshot() const { return {cycle_, profile_, spes_}; }

 private:
  explicit Machine(const MachineConfig& config)
      : profile_(config.profile), spes_(config.spe_count) {}

  Profile profile_;
  std::vector<SPEState> spes_;
  CycleEventStream events_;
  std::uint64_t cycle_ = 0;
};

}  // namespace spu
