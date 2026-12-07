#include "spu/machine.hpp"

#include "spu/channels.hpp"

namespace spu {

std::optional<Machine> Machine::create(const MachineConfig& config) {
  if (config.spe_count < 1 || config.spe_count > kMaxSpes) return std::nullopt;
  return Machine(config);
}

ElfError Machine::load_elf(unsigned spe_index, std::span<const std::uint8_t> image) {
  SPEState& spe = spes_.at(spe_index);
  if (spe.isolation != IsolationPhase::Normal) return ElfError::Isolated;
  const ElfError error =
      spu::load_elf(image, spe, &events_, static_cast<std::uint8_t>(spe_index));
  // A new program: nothing fetched or in flight survives.
  if (error == ElfError::Ok) release_pipeline(spe_index);
  return error;
}

// Drops the pipeline's contents. A stop still waiting for it takes effect.
void Machine::release_pipeline(unsigned spe_index) {
  SPEState& spe = spes_[spe_index];
  if (spe.stop_requested) spe.status &= ~status::kRunning;
  spe.stop_requested = false;
  spe.pipeline_active = false;
  pipelines_[spe_index] = {};
}

void Machine::start(unsigned spe_index) {
  spu::start(spes_.at(spe_index), {&events_, static_cast<std::uint8_t>(spe_index)});
}

StepResult Machine::step_insn(unsigned spe_index) {
  PipelineState& pipeline = pipelines_.at(spe_index);
  if (!pipeline.inflight.empty()) return StepResult::NotRunning;
  release_pipeline(spe_index);  // the clocked front end starts over after functional steps
  const auto id = static_cast<std::uint8_t>(spe_index);
  ChannelUnit channels(&events_, id);
  return spu::step_insn(spes_.at(spe_index), {&events_, id, &channels, profile_});
}

void Machine::step_cycle() {
  events_.begin_cycle(cycle_);
  System view = system();
  // assumed: within a cycle the MFCs are granted in SPE index order.
  std::array<MfcLsAccess, kMaxSpes> dma{};
  for (unsigned i = 0; i < spe_count(); ++i) dma[i] = mfc_step(view, i);
  // The isolated load and exit functions take the SPU: in-flight work is lost.
  for (unsigned i = 0; i < spe_count(); ++i)
    if (spes_[i].isolation == IsolationPhase::Loading ||
        spes_[i].isolation == IsolationPhase::Exiting)
      release_pipeline(i);
  for (unsigned i = 0; i < spe_count(); ++i) isolation_step(view, i);
  const std::uint32_t period = config_.decrementer_period;
  if (period != 0 && cycle_ % period == period - 1)
    for (unsigned i = 0; i < spe_count(); ++i) decrementer_tick(view, i);
  for (unsigned i = 0; i < spe_count(); ++i)
    pipeline_cycle(pipelines_[i], spes_[i], dma[i],
                   {cycle_, profile_, static_cast<std::uint8_t>(i), &events_});
  events_.end_cycle();
  ++cycle_;
}

std::uint32_t Machine::mmio_read(unsigned spe_index, MmioArea area, std::uint32_t offset) {
  check_index(spe_index);
  System view = system();
  return spu::mmio_read(view, spe_index, area, offset);
}

void Machine::mmio_write(unsigned spe_index, MmioArea area, std::uint32_t offset,
                         std::uint32_t value) {
  check_index(spe_index);
  System view = system();
  spu::mmio_write(view, spe_index, area, offset, value);
}

bool Machine::read_storage(std::uint64_t ea, std::span<std::uint8_t> out) {
  System view = system();
  return storage_read(view, kMachineWide, ea, out);
}

bool Machine::write_storage(std::uint64_t ea, std::span<const std::uint8_t> in) {
  System view = system();
  return storage_write(view, kMachineWide, ea, in);
}

void Machine::purge_mfc(unsigned spe_index) {
  check_index(spe_index);
  System view = system();
  mfc_purge(view, spe_index);
}

}  // namespace spu
