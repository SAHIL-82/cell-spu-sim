#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "spu/elf_loader.hpp"
#include "spu/exec.hpp"
#include "spu/interconnect.hpp"
#include "spu/observer.hpp"
#include "spu/pipeline.hpp"
#include "spu/state.hpp"
#include "spu/system.hpp"

namespace spu {

struct MachineConfig {
  Profile profile = Profile::Cell;
  unsigned spe_count = 1;  // 1..kMaxSpes
  SystemConfig system{};
  InterconnectConfig interconnect{};
};

// A copy of everything in the machine between two cycles.
struct CycleSnapshot {
  std::uint64_t cycle = 0;  // cycles completed
  Profile profile = Profile::Cell;
  std::vector<SPEState> spes;
  std::vector<PipelineState> pipelines;
  std::vector<std::uint8_t> main_storage;
  InterconnectState interconnect;

  friend bool operator==(const CycleSnapshot&, const CycleSnapshot&) = default;
};

// Owns the SPEs and the single central clock. Part of spu_timing.
class Machine {
 public:
  // Empty if spe_count or the DRAM latency is out of range.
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
  // step_insn returns NotRunning while the SPE has instructions in the pipeline.
  void start(unsigned spe_index);
  StepResult step_insn(unsigned spe_index);

  // Advances the clock by one SPU cycle: EIB and MIC, MFC engines, isolation,
  // decrementers, then every SPU's pipeline. A running SPU executes on this
  // clock.
  void step_cycle();

  // The PPE's side: MMIO registers and main storage (aliased Local Stores
  // included). spe() above is a debugger's view that bypasses isolation.
  std::uint32_t mmio_read(unsigned spe_index, MmioArea area, std::uint32_t offset);
  void mmio_write(unsigned spe_index, MmioArea area, std::uint32_t offset, std::uint32_t value);
  bool read_storage(std::uint64_t ea, std::span<std::uint8_t> out);
  bool write_storage(std::uint64_t ea, std::span<const std::uint8_t> in);
  std::uint64_t ls_alias(unsigned spe_index) const {
    return config_.spe_base + spe_index * kSpeStride;
  }
  void purge_mfc(unsigned spe_index);
  // PPE traffic on the clock, through the EIB and MIC (read_storage and
  // write_storage above act at once). At most 128 bytes within one line. False
  // if unmapped, or if too many are outstanding. ppe_get models the load's
  // bandwidth only; its data is not returned.
  bool ppe_put(std::uint64_t ea, std::span<const std::uint8_t> data);
  bool ppe_get(std::uint64_t ea, std::uint32_t bytes);
  const InterconnectState& interconnect() const { return interconnect_; }
  // Not owned; must outlive the machine.
  void set_authenticator(IsolationAuthenticator* authenticator) {
    authenticator_ = authenticator;
  }

  const PipelineState& pipeline(unsigned index) const { return pipelines_.at(index); }
  CycleSnapshot snapshot() const {
    return {cycle_, profile_, spes_, pipelines_, ram_, interconnect_};
  }

 private:
  explicit Machine(const MachineConfig& config)
      : profile_(config.profile),
        spes_(config.spe_count),
        pipelines_(config.spe_count),
        ram_(config.system.main_storage_bytes),
        config_(config.system),
        interconnect_config_(config.interconnect) {}

  void release_pipeline(unsigned spe_index);
  bool ppe_request(BusOp op, std::uint64_t ea, std::uint32_t bytes, const LineData& data);
  System system() { return {spes_, ram_, &events_, config_, authenticator_}; }
  void check_index(unsigned spe_index) const { static_cast<void>(spes_.at(spe_index)); }

  Profile profile_;
  std::vector<SPEState> spes_;
  std::vector<PipelineState> pipelines_;
  std::vector<std::uint8_t> ram_;
  SystemConfig config_;
  InterconnectConfig interconnect_config_;
  InterconnectState interconnect_;
  IsolationAuthenticator* authenticator_ = nullptr;
  CycleEventStream events_;
  std::uint64_t cycle_ = 0;
};

}  // namespace spu
