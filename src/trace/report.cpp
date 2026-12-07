#include "spu/report.hpp"

#include <algorithm>

#include "spu/trace.hpp"

namespace spu {
namespace {

constexpr std::size_t index(LostCycle c) { return static_cast<std::size_t>(c); }
constexpr std::size_t index(SingleIssue c) { return static_cast<std::size_t>(c); }

LostCycle refill_cause(FlushReason reason) {
  switch (reason) {
    case FlushReason::Mispredict: return LostCycle::BranchMispredict;
    case FlushReason::ChannelRetry: return LostCycle::ChannelRetry;
    case FlushReason::Sync: return LostCycle::Sync;
    case FlushReason::Start:
    case FlushReason::Interrupt: break;
  }
  return LostCycle::Startup;
}

SingleIssue second_slot_cause(StallReason reason) {
  switch (reason) {
    case StallReason::PipeConflict: return SingleIssue::PipeConflict;
    case StallReason::RawHazard:
    case StallReason::WawHazard: return SingleIssue::RawHazard;
    case StallReason::DpFreeze: return SingleIssue::DpFreeze;
    case StallReason::LsBusy: return SingleIssue::LsBusy;
    case StallReason::ChannelBlocked:
    case StallReason::ChannelRetry: return SingleIssue::ChannelWait;
    case StallReason::IlbEmpty: return SingleIssue::IlbEmpty;
    case StallReason::HintStall: return SingleIssue::HintStall;
    case StallReason::Sync: return SingleIssue::Sync;
    case StallReason::BranchFlush: break;
  }
  return SingleIssue::Other;
}

// value / 10^decimals, rounded to nearest.
std::string fixed(std::uint64_t numerator, std::uint64_t denominator, unsigned decimals) {
  std::uint64_t scale = 1;
  for (unsigned i = 0; i < decimals; ++i) scale *= 10;
  const std::uint64_t v =
      denominator == 0 ? 0 : (numerator * scale + denominator / 2) / denominator;
  std::string fraction = std::to_string(v % scale);
  fraction.insert(0, decimals - fraction.size(), '0');
  return std::to_string(v / scale) + "." + fraction;
}

void row(std::string& out, std::string_view name, std::uint64_t n, std::uint64_t total) {
  std::string line = "    ";
  line += name;
  line.resize(38, ' ');
  std::string count = std::to_string(n);
  line.append(count.size() < 12 ? 12 - count.size() : 1, ' ');
  line += count;
  const std::string percent = fixed(n * 100, total, 1);
  line.append(percent.size() < 7 ? 7 - percent.size() : 1, ' ');
  out += line + percent + "%\n";
}

}  // namespace

std::string_view to_string(LostCycle c) {
  static constexpr std::array<std::string_view, kLostCycleCount> names{
      "RAW hazard",          "pipe/alignment conflict", "FPD issue freeze",
      "branch mispredict",   "HBR stall",               "LS DMA contention",
      "LS busy (hbrp fetch)", "channel block",          "5-cycle channel retry",
      "ILB starvation",      "sync / ordering",         "start-up fetch",
      "drain after stop"};
  return index(c) < names.size() ? names[index(c)] : "unknown";
}

std::string_view to_string(SingleIssue c) {
  static constexpr std::array<std::string_view, kSingleIssueCount> names{
      "pipe conflict", "alignment (odd word)", "RAW hazard",   "FPD issue freeze",
      "LS busy",       "channel wait",         "ILB empty",    "HBR stall",
      "sync / ordering", "branch/stop/sync first"};
  return index(c) < names.size() ? names[index(c)] : "unknown";
}

void TimingCollector::on_cycle_begin(std::uint64_t) {
  now_ = {};
  in_cycle_ = true;
}

void TimingCollector::on_event(const CycleEvent& e) {
  if (!in_cycle_ || e.spe >= kMaxSpes) return;
  CycleState& c = now_[e.spe];
  switch (e.kind) {
    case EventKind::Issue:
      c.active = true;
      if (c.issued++ == 0) c.first_pc = e.pc;
      refilling_[e.spe] = false;
      break;
    case EventKind::Stall:
      c.active = true;
      if (!c.stalled) c.stall = static_cast<StallReason>(e.args[0]);
      c.stalled = true;
      break;
    case EventKind::StageEnter: c.active = true; break;
    case EventKind::Flush:
      c.active = true;
      refilling_[e.spe] = true;
      refill_[e.spe] = static_cast<FlushReason>(e.args[0]);
      break;
    case EventKind::InsnExecute: ++totals_[e.spe].retired; break;
    case EventKind::LsDeny:
      if (e.args[1] == static_cast<std::uint64_t>(LsClient::Dma)) {
        ++totals_[e.spe].ls_denied_by_dma;
        const auto loser = static_cast<LsClient>(e.args[0]);
        if (loser == LsClient::Load || loser == LsClient::Store) c.denied_by_dma = true;
      }
      break;
    default: break;
  }
}

void TimingCollector::on_cycle_end(std::uint64_t) {
  in_cycle_ = false;
  for (unsigned i = 0; i < kMaxSpes; ++i) {
    const CycleState& c = now_[i];
    if (!c.active) continue;
    SpeTiming& t = totals_[i];
    ++t.cycles;
    if (c.issued >= 2) {
      ++t.dual_cycles;
      continue;
    }
    if (c.issued == 1) {
      ++t.single_cycles;
      const SingleIssue why = c.stalled                    ? second_slot_cause(c.stall)
                              : (c.first_pc & 4u) != 0     ? SingleIssue::OddWord
                                                           : SingleIssue::Other;
      ++t.single[index(why)];
      continue;
    }
    LostCycle why = LostCycle::Drain;
    if (!c.stalled) {
      if (refilling_[i]) why = refill_cause(refill_[i]);
    } else {
      switch (c.stall) {
        case StallReason::RawHazard:
        case StallReason::WawHazard: why = LostCycle::RawHazard; break;
        case StallReason::PipeConflict: why = LostCycle::PipeConflict; break;
        case StallReason::DpFreeze: why = LostCycle::DpFreeze; break;
        case StallReason::LsBusy:
          why = c.denied_by_dma ? LostCycle::LsDma : LostCycle::LsOther;
          break;
        case StallReason::ChannelBlocked: why = LostCycle::ChannelBlocked; break;
        case StallReason::IlbEmpty:
          why = refilling_[i] ? refill_cause(refill_[i]) : LostCycle::IlbStarved;
          break;
        case StallReason::HintStall: why = LostCycle::HintStall; break;
        case StallReason::Sync: why = LostCycle::Sync; break;
        case StallReason::BranchFlush: why = LostCycle::BranchMispredict; break;
        case StallReason::ChannelRetry: why = LostCycle::ChannelRetry; break;
      }
    }
    ++t.lost[index(why)];
  }
}

std::string format_timing_report(const TimingCollector& collector, unsigned spe_count,
                                 Profile profile) {
  std::string out = "SPU timing report (profile ";
  out += profile == Profile::Cell ? "cell" : "celledp";
  out += "; modeled, not measured on hardware)\n";
  for (unsigned i = 0; i < std::min(spe_count, kMaxSpes); ++i) {
    const SpeTiming& t = collector.spe(i);
    out += "\nSPE " + std::to_string(i) + "\n";
    if (t.cycles == 0) {
      out += "  did not run\n";
      continue;
    }
    out += "  total cycles          " + std::to_string(t.cycles) + "\n";
    out += "  retired instructions  " + std::to_string(t.retired) + "\n";
    out += "  CPI                   " + fixed(t.cycles, t.retired, 3) + "\n";
    out += "  IPC                   " + fixed(t.retired, t.cycles, 3) + "\n";
    out += "  dual-issue rate       " + fixed(t.dual_cycles * 100, t.issue_cycles(), 1) +
           "% of issue cycles\n";
    out += "  LS grants lost to DMA " + std::to_string(t.ls_denied_by_dma) + "\n";
    out += "  cycle breakdown\n";
    row(out, "dual issue", t.dual_cycles, t.cycles);
    row(out, "single issue", t.single_cycles, t.cycles);
    for (std::size_t k = 0; k < kLostCycleCount; ++k)
      if (k != index(LostCycle::PipeConflict) || t.lost[k] != 0)
        row(out, to_string(static_cast<LostCycle>(k)), t.lost[k], t.cycles);
    // A pipe or alignment conflict costs the second slot, never a whole cycle.
    out += "  why single issue (share of single-issue cycles)\n";
    row(out, "pipe/alignment conflict",
        t.at(SingleIssue::PipeConflict) + t.at(SingleIssue::OddWord), t.single_cycles);
    for (std::size_t k = index(SingleIssue::OddWord) + 1; k < kSingleIssueCount; ++k)
      if (t.single[k] != 0)
        row(out, to_string(static_cast<SingleIssue>(k)), t.single[k], t.single_cycles);
  }
  return out;
}

}  // namespace spu
