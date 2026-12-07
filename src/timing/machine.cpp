#include "spu/machine.hpp"

namespace spu {

std::optional<Machine> Machine::create(const MachineConfig& config) {
  if (config.spe_count < 1 || config.spe_count > kMaxSpes) return std::nullopt;
  return Machine(config);
}

ElfError Machine::load_elf(unsigned spe_index, std::span<const std::uint8_t> image) {
  return spu::load_elf(image, spes_.at(spe_index), &events_,
                       static_cast<std::uint8_t>(spe_index));
}

void Machine::start(unsigned spe_index) {
  spu::start(spes_.at(spe_index), {&events_, static_cast<std::uint8_t>(spe_index), nullptr, profile_});
}

StepResult Machine::step_insn(unsigned spe_index) {
  return spu::step_insn(spes_.at(spe_index),
                        {&events_, static_cast<std::uint8_t>(spe_index), nullptr});
}

void Machine::step_cycle() {
  events_.begin_cycle(cycle_);
  events_.end_cycle();
  ++cycle_;
}

}  // namespace spu
