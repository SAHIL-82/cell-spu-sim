#pragma once

// Runs a program on the clock and reads the timing out of the event stream.
#include <algorithm>
#include <cstdint>
#include <vector>

#include "support/system_rig.hpp"

namespace spu::test {

inline std::uint32_t nop() { return enc::rr(Opcode::i_nop); }
inline std::uint32_t lnop() { return enc::rr(Opcode::i_lnop); }
inline std::uint32_t stop() { return enc::rr(Opcode::i_stop); }

struct Clock : Rig {
  explicit Clock(Profile profile = Profile::Cell) : Rig(1, config_for(profile)) {}
  static MachineConfig config_for(Profile profile) {
    MachineConfig c;
    c.profile = profile;
    return c;
  }

  void code(std::uint32_t at, const std::vector<std::uint32_t>& words) {
    for (std::size_t i = 0; i < words.size(); ++i)
      put_word(spe(), at + static_cast<std::uint32_t>(4 * i), words[i]);
  }
  bool done() const {
    return (m.spe(0).status & status::kRunning) == 0 && m.pipeline(0).inflight.empty();
  }
  // Starts at address 0 and clocks until the SPU has stopped and drained.
  void go(unsigned limit = 20000) {
    m.start(0);
    resume(limit);
  }
  void resume(unsigned limit = 20000) {
    for (unsigned k = 0; k < limit && !done(); ++k) m.step_cycle();
    ASSERT_TRUE(done());
  }

  // Cycles at which the instruction at `pc` issued.
  std::vector<std::uint64_t> issues(std::uint32_t pc) const {
    std::vector<std::uint64_t> out;
    for (const CycleEvent& e : log.events)
      if (e.kind == EventKind::Issue && e.pc == pc) out.push_back(e.cycle);
    return out;
  }
  std::uint64_t at(std::uint32_t pc) const {
    const auto v = issues(pc);
    EXPECT_EQ(v.size(), 1u) << "pc " << pc;
    return v.empty() ? 0 : v[0];
  }
  std::size_t count(EventKind kind, std::uint64_t arg0) const {
    std::size_t n = 0;
    for (const CycleEvent& e : log.events) n += e.kind == kind && e.args[0] == arg0;
    return n;
  }
  std::size_t stalls(StallReason r) const {
    return count(EventKind::Stall, static_cast<std::uint64_t>(r));
  }
  std::size_t flushes(FlushReason r) const {
    return count(EventKind::Flush, static_cast<std::uint64_t>(r));
  }
  std::size_t hints(HintPhase p) const {
    return count(EventKind::HintState, static_cast<std::uint64_t>(p));
  }
  // Stalls of one reason after the first instruction has issued.
  std::size_t stalls_after_start(StallReason r) const {
    std::size_t n = 0;
    bool started = false;
    for (const CycleEvent& e : log.events) {
      started = started || e.kind == EventKind::Issue;
      n += started && e.kind == EventKind::Stall && e.args[0] == static_cast<std::uint64_t>(r);
    }
    return n;
  }
};

}  // namespace spu::test
