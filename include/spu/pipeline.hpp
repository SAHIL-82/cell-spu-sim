#pragma once

#include <array>
#include <cstdint>

#include "spu/exec.hpp"
#include "spu/fixed_queue.hpp"
#include "spu/system.hpp"

// Layer 2: the SPU pipeline. Everything in flight is a record that holds its
// stage and moves only when the clock steps. All of it is plain data here, so
// that CycleSnapshot can copy it. Semantics are spu_core's (exec.hpp).
namespace spu {

namespace timing {
// spec: the Local Store read and write pipelines.
inline constexpr unsigned kLsReadStages = 6;  // memdec, bank, WL, SA, RL, writeback
inline constexpr unsigned kLsWriteStages = 4;
// assumed: the stage at which a read samples the array and a write changes it.
inline constexpr unsigned kLsArrayStage = 4;
// ref (Handbook B.1.4): cycles from an instruction fetch request to its
// instructions being issuable. The first 6 are the LS read; the rest are
// unnamed ILB fill stages (assumed).
inline constexpr unsigned kFetchStages = 15;
// assumed: the age at which a branch resolves (the Handbook's BR stage). With
// kFetchStages this gives the 18-cycle mispredict penalty (spec).
inline constexpr unsigned kResolveAge = 4;
// spec: a hint closer to its branch than 4 instruction pairs + 1 cycle is ignored.
inline constexpr unsigned kHintMinPairs = 4;
inline constexpr unsigned kHintMinCycles = 5;
// ref (Handbook B-1 note 4): a channel instruction this soon after one to the
// same channel is retried with a flush.
inline constexpr unsigned kChannelRetryWindow = 5;
// ref (Handbook B-5, B-6): results are staged to this unit depth, then spend a
// pre-writeback stage and are written to the register file in program order.
inline constexpr unsigned kCellDepth = 7;
inline constexpr unsigned kEdpDepth = 9;
}  // namespace timing

// One issued instruction. `age` is the number of cycles since issue; the stage
// it occupies is age + 1. The result is readable once age reaches `latency`.
struct InflightInsn {
  InsnId id;
  DecodedInsn insn;
  ExecResult result;
  std::uint8_t age = 0;
  std::uint8_t latency = 0;
  std::uint8_t commit_age = 0;  // register file write
  std::uint8_t stall = 0;       // cycles for which it freezes all issue
  std::uint8_t pipe = 0;

  friend bool operator==(const InflightInsn&, const InflightInsn&) = default;
};

// A pipeline flush waiting to resolve; it moves like an instruction.
struct PendingFlush {
  bool active = false;
  FlushReason reason = FlushReason::Start;
  std::uint8_t age = 0;
  std::uint32_t target = 0;

  friend bool operator==(const PendingFlush&, const PendingFlush&) = default;
};

// One access in the Local Store array pipeline.
struct LsAccess {
  LsClient client = LsClient::None;
  bool write = false;
  std::uint8_t stage = 0;  // 1..6 for reads, 1..4 for writes
  std::uint32_t address = 0;
  std::uint32_t bytes = 0;
  SubArrayRange subarrays{0, 0};
  std::uint64_t tag = 0;  // instruction seq, or fetch id

  friend bool operator==(const LsAccess&, const LsAccess&) = default;
};

// A 128-byte instruction fetch, from request to delivery.
struct FetchOp {
  std::uint64_t id = 0;
  LsClient kind = LsClient::None;  // Hint, FlushFetch or InlineFetch
  std::uint32_t address = 0;       // 64-byte aligned
  std::uint8_t stage = 0;          // 0: waiting for the LS port
  std::uint8_t slot = 0;           // prefetch buffer it will fill
  std::array<std::uint32_t, 32> words{};

  friend bool operator==(const FetchOp&, const FetchOp&) = default;
};

enum class LineState : std::uint8_t { Empty, Requested, Valid };

struct FetchLine {
  LineState state = LineState::Empty;
  std::uint32_t base = 0;
  std::array<std::uint32_t, 32> words{};

  friend bool operator==(const FetchLine&, const FetchLine&) = default;
};

// The 3.5-line instruction buffer (spec): half a line feeding issue, two inline
// prefetch lines, and the one-line branch target buffer.
struct Ilb {
  bool issue_valid = false;
  std::uint32_t issue_base = 0;  // 64-byte aligned
  std::array<std::uint32_t, 16> issue{};
  std::array<FetchLine, 2> prefetch{};
  FetchLine target;                 // SMBTB
  std::uint32_t next_prefetch = 0;  // next sequential line to request

  friend bool operator==(const Ilb&, const Ilb&) = default;
};

// The single active branch hint.
struct HintEntry {
  bool armed = false;
  std::uint32_t trigger = 0;  // address of the hinted branch
  std::uint32_t target = 0;
  std::uint64_t issued = 0;  // cycle the hint issued
  std::uint64_t group = 0;   // fetch group the hint issued in

  friend bool operator==(const HintEntry&, const HintEntry&) = default;
};

struct PipelineState {
  bool front_valid = false;  // false until the SPU runs on the clock
  bool halting = false;      // a stopping instruction is in flight
  bool prefetch_boost = false;  // hbrp: the next free LS cycle goes to inline fetch
  std::uint32_t issue_pc = 0;

  FixedQueue<InflightInsn, 40> inflight;  // program order
  PendingFlush flush;
  FixedQueue<LsAccess, 8> ls;
  FixedQueue<FetchOp, 8> fetches;
  Ilb ilb;
  HintEntry hint;
  LsClient port = LsClient::None;  // who took the LS port in the last cycle

  std::uint64_t groups = 0;         // fetch groups issue has started
  std::uint32_t last_issue_pc = 0;  // to tell where a group ends
  bool group_open = false;          // the next odd word belongs to the last group
  std::uint64_t flushed_group = 0;  // first group after a flush: hints disabled
  bool arrival_valid = false;       // the instruction waiting at issue
  std::uint32_t arrival_pc = 0;
  std::uint64_t arrival_cycle = 0;
  std::array<std::uint64_t, 128> channel_issued{};  // cycle + 1 of the last access
  std::uint64_t next_fetch_id = 1;

  friend bool operator==(const PipelineState&, const PipelineState&) = default;
};

struct PipelineContext {
  std::uint64_t cycle = 0;
  Profile profile = Profile::Cell;
  std::uint8_t spe_id = 0;
  CycleEventStream* events = nullptr;
};

// One SPU cycle. `dma` is the Local Store access the MFC made this cycle.
void pipeline_cycle(PipelineState& pipeline, SPEState& spe, const MfcLsAccess& dma,
                    const PipelineContext& context);

}  // namespace spu
