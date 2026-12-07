#pragma once

#include <cstdint>

#include "spu/isa.hpp"
#include "spu/observer.hpp"
#include "spu/state.hpp"

// Instruction semantics (Layer 1). Each instruction is split into decode,
// operand read, a pure execute(), the memory or channel access, and commit, so
// that the timing layer can decide when each happens (ARCHITECTURE.md 3).
namespace spu {

// Values of the registers the instruction reads; the others are zero.
struct Operands {
  Vec128 ra, rb, rc, rt;
};

struct ExecContext {
  std::uint32_t pc = 0;
  std::uint32_t lslr = kDefaultLslr;
  std::uint32_t srr0 = 0;
  bool external_condition = false;  // SPU_RdEventStat count != 0 (bisled)
  Profile profile = Profile::Cell;
  Vec128 fpscr;  // rounding modes, and the value fscrrd returns
};

enum class MemOp : std::uint8_t { None, Load, Store };
enum class ChannelOp : std::uint8_t { None, Read, Write, Count };
enum class StopKind : std::uint8_t { None, Stop, Halt, InvalidInstruction, InvalidChannel };
enum class InterruptChange : std::uint8_t { None, Enable, Disable, Undefined };

struct ExecResult {
  Vec128 rt;  // value for RT; also the data of a store
  std::uint32_t next_pc = 0;
  std::uint32_t address = 0;  // Local Store address of a load or store
  std::uint16_t stop_code = 0;
  bool write_rt = false;
  bool is_branch = false;
  bool branch_taken = false;
  bool unimplemented = false;  // a later phase provides this instruction
  MemOp mem = MemOp::None;
  ChannelOp channel_op = ChannelOp::None;
  std::uint8_t channel = 0;
  StopKind stop = StopKind::None;
  InterruptChange interrupts = InterruptChange::None;
  // Sticky FPSCR bits to set, or with write_fpscr the whole new value (fscrwr).
  Vec128 fpscr;
  bool write_fpscr = false;
  // cflts/cfltu: lanes (bit k = slot k) in the range hardware probes did not model.
  std::uint8_t unmodeled_lanes = 0;

  friend bool operator==(const ExecResult&, const ExecResult&) = default;
};

// Pure: depends only on its arguments.
ExecResult execute(const DecodedInsn& insn, const Operands& operands, const ExecContext& context);

enum class ChannelStatus : std::uint8_t { Ok, Blocked, Invalid };

// rdch, wrch and rchcnt act through this; ChannelUnit (channels.hpp) is the SPE's.
class ChannelInterface {
 public:
  virtual ~ChannelInterface() = default;
  virtual std::uint32_t count(const SPEState& spe, unsigned channel) const = 0;
  virtual ChannelStatus read(SPEState& spe, unsigned channel, std::uint32_t& value) = 0;
  virtual ChannelStatus write(SPEState& spe, unsigned channel, std::uint32_t value) = 0;
};

struct StepOptions {
  CycleEventStream* events = nullptr;
  std::uint8_t spe_id = 0;
  ChannelInterface* channels = nullptr;  // without it, channel instructions are Unimplemented
  Profile profile = Profile::Cell;       // gates the PowerXCell 8i instructions
};

enum class StepResult : std::uint8_t {
  Ok,
  Stopped,         // this instruction stopped the SPU (see SPEState::status)
  NotRunning,      // nothing was executed
  Unimplemented,   // nothing changed: channel instruction without a ChannelInterface
  ChannelBlocked,  // only the waiting status bit changed: retry later
};

// Host action: clears the stop reason and code and sets the running bit. The
// isolation bits are kept.
void start(SPEState& spe, const StepOptions& options = {});

// Executes the instruction at the PC completely.
StepResult step_insn(SPEState& spe, const StepOptions& options = {});

// --- The steps step_insn is made of ------------------------------------------
//
// The timing layer calls these at the cycles where each happens, so both modes
// run the same code. seq is the dynamic instruction number.
struct InsnId {
  std::uint32_t pc = 0;
  std::uint32_t raw = 0;
  std::uint64_t seq = 0;

  friend bool operator==(const InsnId&, const InsnId&) = default;
};

ExecContext make_context(const SPEState& spe, std::uint32_t pc, const StepOptions& options);
// With interrupts enabled and an event pending: saves the PC in SRR0 and goes
// to address 0. Returns whether it did.
bool take_interrupt(SPEState& spe, const StepOptions& options);
// rdch, wrch, rchcnt (result.channel_op != None). options.channels must be set.
// Blocked changes only the waiting status bit; otherwise result holds the value
// read, or StopKind::InvalidChannel.
ChannelStatus access_channel(SPEState& spe, ExecResult& result, const InsnId& id,
                             const StepOptions& options);
// An instruction other than a channel access ends a wait (after an interrupt).
void end_channel_wait(SPEState& spe, const InsnId& id, const StepOptions& options);
// The load or store of result.mem, if any.
void access_memory(SPEState& spe, ExecResult& result, const InsnId& id,
                   const StepOptions& options);
// The interrupt-enable change of a taken branch.
void apply_interrupt_change(SPEState& spe, const ExecResult& result, const InsnId& id,
                            const StepOptions& options);
// Writes RT, FPSCR, PC and the stop state, and counts the instruction.
StepResult retire(SPEState& spe, const DecodedInsn& insn, const ExecResult& result,
                  const InsnId& id, const StepOptions& options);

struct RunResult {
  std::uint64_t executed = 0;  // instructions that completed
  StepResult last = StepResult::Ok;
};

// Steps until a result other than Ok, or until `limit` instructions.
RunResult run(SPEState& spe, std::uint64_t limit, const StepOptions& options = {});

}  // namespace spu
