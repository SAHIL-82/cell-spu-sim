#pragma once

// The cycle debugger behind spu_cli. It is an observer of the machine: the
// views print the machine's records and the events of the last cycle.
#include <array>
#include <cstdint>
#include <iosfwd>
#include <set>
#include <string>
#include <vector>

#include "spu/spu.hpp"

namespace spu::cli {

class Debugger final : public CycleObserver {
 public:
  // The machine and stream must outlive the debugger. It starts observing at the
  // first command, so that a batch run() builds no events on its account.
  Debugger(Machine& machine, std::ostream& out, std::uint64_t max_cycles);

  // Executes one command line. False after `quit`.
  bool command(const std::string& line);
  // Reads commands until `quit` or end of input.
  void repl(std::istream& in, bool prompt);

  // Clocks until every SPU has stopped and no DMA is outstanding, a breakpoint
  // issues, `limit` cycles pass or the machine reaches max_cycles.
  enum class Halt : std::uint8_t { Idle, Breakpoint, Limit, MaxCycles };
  Halt run(std::uint64_t limit);
  bool idle() const;

  void on_cycle_begin(std::uint64_t cycle) override;
  void on_event(const CycleEvent& event) override;
  void on_cycle_end(std::uint64_t cycle) override;

 private:
  void step();  // one cycle
  bool at_max_cycles();  // and says so
  void report_position();
  void inspect_pipe(unsigned spe);
  void inspect_ls(unsigned spe);
  void inspect_mfc(unsigned spe);
  void inspect_eib();
  void inspect_regs(unsigned spe, const std::vector<std::string>& which);
  void disasm(unsigned spe, std::uint32_t address, unsigned count);

  Machine& m_;
  std::ostream& out_;
  std::uint64_t max_cycles_;
  std::set<std::uint32_t> breakpoints_;
  std::vector<CycleEvent> last_;  // events of the last completed cycle
  bool in_cycle_ = false;
  bool attached_ = false;
  std::array<std::uint64_t, kMaxSpes> retired_{};
  std::uint64_t mic_grants_ = 0;
  std::uint64_t first_cycle_ = 0;
};

}  // namespace spu::cli
