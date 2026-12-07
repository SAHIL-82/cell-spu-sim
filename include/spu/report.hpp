#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

#include "spu/observer.hpp"
#include "spu/types.hpp"

// An spu_timing-style performance summary, collected from the event stream of a
// clocked run (spu_trace). Functional step_insn() execution is not counted.
namespace spu {

// Why a cycle issued nothing. Every active cycle is either an issue cycle or
// has exactly one of these, so they add up to the total.
enum class LostCycle : std::uint8_t {
  RawHazard,         // waiting for a register (or FPSCR) result
  PipeConflict,      // reserved for completeness: slot 0 can take either pipe
  DpFreeze,          // Cell double precision freezes both pipes
  BranchMispredict,  // flush cycles and the refill that follows them
  HintStall,         // hinted branch waiting for its target
  LsDma,             // load or store lost the Local Store port to DMA
  LsOther,           // lost it to an hbrp-boosted instruction fetch
  ChannelBlocked,
  ChannelRetry,  // 5-cycle retry: flush and refill
  IlbStarved,    // instruction buffer empty with no flush to blame
  Sync,          // sync, dsync, ordering before wrch, interrupt drain
  Startup,       // first fetch after the SPU starts or takes an interrupt
  Drain,         // after a stop issued, until the pipes are empty
  kCount
};
inline constexpr std::size_t kLostCycleCount = static_cast<std::size_t>(LostCycle::kCount);

// Why an issue cycle issued one instruction and not two.
enum class SingleIssue : std::uint8_t {
  PipeConflict,  // the pair is not even then odd
  OddWord,       // issue started at the second word of a doubleword
  RawHazard,
  DpFreeze,
  LsBusy,
  ChannelWait,  // the second instruction blocked or was retried
  IlbEmpty,
  HintStall,
  Sync,
  Other,  // a branch, stop or sync in the first slot
  kCount
};
inline constexpr std::size_t kSingleIssueCount = static_cast<std::size_t>(SingleIssue::kCount);

std::string_view to_string(LostCycle cause);
std::string_view to_string(SingleIssue cause);

struct SpeTiming {
  std::uint64_t cycles = 0;  // cycles in which the SPU issued, stalled or drained
  std::uint64_t retired = 0;
  std::uint64_t single_cycles = 0;
  std::uint64_t dual_cycles = 0;
  std::array<std::uint64_t, kLostCycleCount> lost{};
  std::array<std::uint64_t, kSingleIssueCount> single{};
  // Local Store arbitration losses to DMA, instruction fetches included.
  std::uint64_t ls_denied_by_dma = 0;

  std::uint64_t issue_cycles() const { return single_cycles + dual_cycles; }
  std::uint64_t at(LostCycle cause) const { return lost[static_cast<std::size_t>(cause)]; }
  std::uint64_t at(SingleIssue cause) const { return single[static_cast<std::size_t>(cause)]; }

  friend bool operator==(const SpeTiming&, const SpeTiming&) = default;
};

class TimingCollector final : public CycleObserver {
 public:
  void on_cycle_begin(std::uint64_t cycle) override;
  void on_event(const CycleEvent& event) override;
  void on_cycle_end(std::uint64_t cycle) override;

  const SpeTiming& spe(unsigned index) const { return totals_.at(index); }

 private:
  struct CycleState {
    bool active = false;
    unsigned issued = 0;
    std::uint32_t first_pc = 0;
    bool stalled = false;
    StallReason stall = StallReason::RawHazard;  // the first one this cycle
    bool denied_by_dma = false;
  };
  std::array<SpeTiming, kMaxSpes> totals_{};
  std::array<CycleState, kMaxSpes> now_{};
  // The flush whose refill is under way, until the next issue.
  std::array<bool, kMaxSpes> refilling_{};
  std::array<FlushReason, kMaxSpes> refill_{};
  bool in_cycle_ = false;
};

// Percentages and ratios are computed in integers, so reports are identical on
// every host.
std::string format_timing_report(const TimingCollector& collector, unsigned spe_count,
                                 Profile profile);

}  // namespace spu
