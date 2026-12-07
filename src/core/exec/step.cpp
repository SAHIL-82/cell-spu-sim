// Functional execution: every step of one instruction, back to back.
#include "spu/exec.hpp"

namespace spu {
namespace {

// Status bits that survive a start or a stop.
constexpr std::uint32_t kIsolationBits =
    status::kIsolated | status::kIsolatedLoadStatus | status::kIsolatedExitStatus;

// Emits events for one instruction. Does nothing without an observer.
class Emitter {
 public:
  Emitter(const StepOptions& options, std::uint32_t pc, std::uint32_t word, std::uint64_t seq)
      : stream_(options.events != nullptr && options.events->enabled() ? options.events : nullptr),
        pc_(pc),
        word_(word),
        seq_(seq),
        spe_(options.spe_id) {}

  void operator()(Component comp, EventKind kind, std::array<std::uint64_t, 4> args,
                  std::uint16_t flags = 0) const {
    if (stream_ == nullptr) return;
    CycleEvent e;
    e.comp = comp;
    e.kind = kind;
    e.args = args;
    e.flags = flags;
    e.pc = pc_;
    e.insn = word_;
    e.seq = seq_;
    e.spe = spe_;
    stream_->emit(e);
  }

 private:
  CycleEventStream* stream_;
  std::uint32_t pc_;
  std::uint32_t word_;
  std::uint64_t seq_;
  std::uint8_t spe_;
};

void set_status(SPEState& spe, std::uint32_t value, const Emitter& emit) {
  if (value == spe.status) return;
  emit(Component::Pipe, EventKind::StatusChange, {spe.status, value, 0, 0});
  spe.status = value;
}

Operands read_operands(const SPEState& spe, const DecodedInsn& d) {
  Operands o;
  if (d.op == Opcode::Invalid) return o;
  const InsnInfo& info = insn_info(d.op);
  if (info.reads_ra) o.ra = spe.gpr[d.ra];
  if (info.reads_rb) o.rb = spe.gpr[d.rb];
  if (info.reads_rc) o.rc = spe.gpr[d.rc];
  if (info.reads_rt) o.rt = spe.gpr[d.rt];
  return o;
}

}  // namespace

void start(SPEState& spe, const StepOptions& options) {
  const Emitter emit(options, spe.pc, 0, spe.instructions);
  set_status(spe, (spe.status & kIsolationBits) | status::kRunning, emit);
}

StepResult step_insn(SPEState& spe, const StepOptions& options) {
  if ((spe.status & status::kRunning) == 0) return StepResult::NotRunning;
  // The isolated load and exit functions own the SPU while they run.
  if (spe.isolation == IsolationPhase::Loading || spe.isolation == IsolationPhase::Exiting)
    return StepResult::NotRunning;

  // An enabled event with interrupts on: save the PC and go to address 0.
  if (spe.interrupts_enabled && spe.events.count != 0) {
    const Emitter taken(options, spe.pc, 0, spe.instructions);
    taken(Component::Branch, EventKind::Interrupt, {spe.pc, 0, 0, 0});
    spe.srr0 = spe.pc;
    spe.pc = 0;
    spe.interrupts_enabled = false;
  }

  const std::uint32_t lslr = spe.ls.lslr();
  const std::uint32_t pc = spe.pc & lslr & ~3u;
  const DecodedInsn d = decode(spe.ls.read_u32(pc));
  const Emitter emit(options, pc, d.raw, spe.instructions);

  ExecContext context;
  context.pc = pc;
  context.lslr = lslr;
  context.srr0 = spe.srr0;
  context.profile = options.profile;
  context.fpscr = spe.fpscr.value();
  context.external_condition = options.channels != nullptr
                                   ? options.channels->count(spe, 0) != 0
                                   : spe.events.count;
  ExecResult r = execute(d, read_operands(spe, d), context);

  const auto unimplemented = [&] {
    emit(Component::Diag, EventKind::Warning,
         {static_cast<std::uint64_t>(WarningCode::Unimplemented),
          static_cast<std::uint64_t>(d.op), 0, 0});
    return StepResult::Unimplemented;
  };
  if (r.unimplemented) return unimplemented();

  std::uint32_t stopped_status = 0;

  if (r.channel_op != ChannelOp::None) {
    if (options.channels == nullptr) return unimplemented();
    std::uint32_t value = 0;
    ChannelStatus result = ChannelStatus::Ok;
    if (r.channel_op == ChannelOp::Count)
      value = options.channels->count(spe, r.channel);
    else if (r.channel_op == ChannelOp::Read)
      result = options.channels->read(spe, r.channel, value);
    else
      result = options.channels->write(spe, r.channel, r.rt.preferred_u32());

    if (result == ChannelStatus::Blocked) {
      emit(Component::Channel, EventKind::ChannelBlock, {r.channel, 0, 0, 0});
      set_status(spe, spe.status | status::kWaitingForChannel, emit);
      return StepResult::ChannelBlocked;
    }
    if (result == ChannelStatus::Invalid) {
      stopped_status = status::kInvalidChannel;
      r.write_rt = false;
    } else if (r.channel_op == ChannelOp::Write) {
      emit(Component::Channel, EventKind::ChannelWrite, {r.channel, r.rt.preferred_u32(), 0, 0});
    } else {
      r.rt = Vec128::from_words(value, 0, 0, 0);
      if (r.channel_op == ChannelOp::Read)
        emit(Component::Channel, EventKind::ChannelRead, {r.channel, value, 0, 0});
    }
  }

  set_status(spe, spe.status & ~status::kWaitingForChannel, emit);

  if (r.mem == MemOp::Load) {
    r.rt = spe.ls.read_quad(r.address);
    emit(Component::Ls, EventKind::MemRead, {r.address, r.rt.u64(0), r.rt.u64(1), 0});
  } else if (r.mem == MemOp::Store) {
    spe.ls.write_quad(r.address, r.rt);
    emit(Component::Ls, EventKind::MemWrite, {r.address, r.rt.u64(0), r.rt.u64(1), 0});
  }

  if (r.write_rt) {
    const Vec128 old = spe.gpr[d.rt];
    spe.gpr[d.rt] = r.rt;
    emit(Component::RegFile, EventKind::RegWrite,
         {old.u64(0), old.u64(1), r.rt.u64(0), r.rt.u64(1)}, d.rt);
  }

  {
    const Vec128 old = spe.fpscr.value();
    if (r.write_fpscr)
      spe.fpscr.write(r.fpscr);
    else
      spe.fpscr.raise(r.fpscr);
    const Vec128& now = spe.fpscr.value();
    if (now != old)
      emit(Component::RegFile, EventKind::FpscrChange,
           {old.u64(0), old.u64(1), now.u64(0), now.u64(1)});
  }

  if (r.unmodeled_lanes != 0) {
    emit(Component::Diag, EventKind::Warning,
         {static_cast<std::uint64_t>(WarningCode::ConvertUnmodeled),
          static_cast<std::uint64_t>(d.op), r.unmodeled_lanes,
          static_cast<std::uint64_t>(d.imm)});
  }

  if (r.interrupts == InterruptChange::Undefined) {
    // The ISA leaves D=1, E=1 undefined. assumed: no change, with a warning.
    emit(Component::Diag, EventKind::Warning,
         {static_cast<std::uint64_t>(WarningCode::BothInterruptBits), 0, 0, 0});
  } else if (r.interrupts != InterruptChange::None) {
    const bool enable = r.interrupts == InterruptChange::Enable;
    if (enable != spe.interrupts_enabled) {
      emit(Component::Branch, EventKind::InterruptEnable,
           {spe.interrupts_enabled ? 1u : 0u, enable ? 1u : 0u, 0, 0});
      spe.interrupts_enabled = enable;
    }
  }

  switch (r.stop) {
    case StopKind::None:
      break;
    case StopKind::Stop:
      stopped_status = status::kStoppedByStop | (std::uint32_t{r.stop_code} << 16);
      break;
    case StopKind::Halt:  // assumed: halts take effect precisely, at the halt
      stopped_status = status::kStoppedByHalt;
      break;
    case StopKind::InvalidInstruction:
      stopped_status = status::kInvalidInstruction;
      break;
  }

  spe.pc = r.next_pc;
  ++spe.instructions;
  // Single-step mode stops after every instruction (SPU_PrivCntl[S]).
  const bool stepped = (spe.control.priv_cntl & 1u) != 0;
  if (stepped) stopped_status |= status::kSingleStep;
  if (stopped_status != 0)
    set_status(spe, (spe.status & kIsolationBits) | stopped_status, emit);

  std::uint16_t flags = 0;
  if (r.is_branch) flags |= kInsnIsBranch;
  if (r.branch_taken) flags |= kInsnBranchTaken;
  emit(Component::Pipe, EventKind::InsnExecute,
       {static_cast<std::uint64_t>(d.op), r.next_pc, spe.status, 0}, flags);

  return stopped_status != 0 ? StepResult::Stopped : StepResult::Ok;
}

RunResult run(SPEState& spe, std::uint64_t limit, const StepOptions& options) {
  RunResult out;
  while (out.executed < limit) {
    out.last = step_insn(spe, options);
    if (out.last == StepResult::Ok || out.last == StepResult::Stopped) ++out.executed;
    if (out.last != StepResult::Ok) break;
  }
  return out;
}

}  // namespace spu
