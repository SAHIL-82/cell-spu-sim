// The execution pipes, the register scoreboard with forwarding, and in-order
// dual issue (spec: project spec "Execution Core"; ref: Handbook B.1.3, B-1 and
// 24.3.3).
//
// Operands are read, and execute() runs, at issue; the result rides in the
// instruction's record. Loads and stores reach Local Store at the array stage,
// channels at issue, and the register file at commit_age.
//
// assumed: instructions behind a mispredicted branch are not issued at all, so
// wrong-path work takes no Local Store cycles.
#include <algorithm>

#include "engine.hpp"

namespace spu::detail {
namespace {

// A hazard that holds an instruction at issue for this cycle.
struct Hold {
  StallReason reason;
  std::uint64_t detail = 0;
};

bool is_hint(Opcode op) {
  return op == Opcode::i_hbr || op == Opcode::i_hbra || op == Opcode::i_hbrr;
}

}  // namespace

void Engine::advance_pipes() {
  for (std::size_t i = 0; i < p.inflight.size(); ++i) {
    InflightInsn& in = p.inflight.at(i);
    ++in.age;
    emit(Component::Pipe, EventKind::StageEnter,
         {in.pipe, static_cast<std::uint64_t>(in.age) + 1u, in.latency, 0}, in.id);
  }
  // Commit is in program order: only the oldest may leave.
  while (!p.inflight.empty() && p.inflight.at(0).age >= p.inflight.at(0).commit_age) {
    const InflightInsn in = p.inflight.at(0);
    p.inflight.erase(0);
    retire(spe, in.insn, in.result, in.id, options);
  }
  // Whatever was holding issue for a stop has now retired. (Single-step may
  // have been switched off in flight, in which case it did not stop.)
  if (p.inflight.empty()) p.halting = false;
  if (p.flush.active && ++p.flush.age >= timing::kResolveAge) {
    const PendingFlush f = p.flush;
    p.flush = {};
    flush_to(f.target, f.reason);
  }
}

void Engine::issue() {
  const bool edp = ctx.profile == Profile::CellEdp;
  const auto stall = [&](const Hold& h, const InsnId& id, unsigned pipe) {
    emit(Component::Issue, EventKind::Stall,
         {static_cast<std::uint64_t>(h.reason), pipe, h.detail, 0}, id);
  };
  const auto next_id = [&](std::uint32_t pc, std::uint32_t raw) {
    return InsnId{pc, raw, spe.instructions + p.inflight.size()};
  };

  if (p.halting) return;
  const InsnId here = next_id(p.issue_pc, 0);
  if (p.flush.active) {
    stall({p.flush.reason == FlushReason::ChannelRetry ? StallReason::ChannelRetry
           : p.flush.reason == FlushReason::Sync       ? StallReason::Sync
                                                       : StallReason::BranchFlush},
          here, 0);
    return;
  }
  // A double-precision instruction freezes both pipes while it is young.
  for (std::size_t i = 0; i < p.inflight.size(); ++i) {
    const InflightInsn& in = p.inflight.at(i);
    if (in.age >= 1 && in.age <= in.stall) {
      stall({StallReason::DpFreeze}, here, 0);
      return;
    }
  }
  // An interrupt is taken between instructions, once the pipes are empty.
  if (spe.interrupts_enabled && spe.events.count != 0) {
    if (!p.inflight.empty()) {
      stall({StallReason::Sync}, here, 0);
      return;
    }
    spe.pc = p.issue_pc;
    take_interrupt(spe, options);
    flush_to(spe.pc, FlushReason::Interrupt);
    return;
  }

  bool even_issued = false;  // slot 0 went to the even pipe this cycle
  for (unsigned slot = 0; slot < 2; ++slot) {
    const std::uint32_t pc = p.issue_pc;
    std::uint32_t word = 0;
    if (!fetch_word(pc, word)) {
      stall({StallReason::IlbEmpty}, next_id(pc, 0), slot);
      return;
    }
    const DecodedInsn d = decode(word);
    const bool valid = d.op != Opcode::Invalid;
    const InsnInfo* info = valid ? &insn_info(d.op) : nullptr;
    const unsigned pipe = valid ? info->pipe : 0u;
    const InsnId id = next_id(pc, word);

    // Only an even-then-odd pair of one doubleword issues together.
    if (slot == 1 && (!even_issued || pipe != 1)) {
      stall({StallReason::PipeConflict}, id, pipe);
      return;
    }
    if (!p.arrival_valid || p.arrival_pc != pc) {
      p.arrival_valid = true;
      p.arrival_pc = pc;
      p.arrival_cycle = ctx.cycle;
    }
    const bool same_group = p.group_open && pc == p.last_issue_pc + 4 && (pc & 4u) != 0;
    const std::uint64_t group = p.groups + (same_group ? 0 : 1);

    // --- Register operands: the youngest writer in flight, else the file. ---
    Operands operands;
    struct Source {
      unsigned reg = 0;
      Vec128* value = nullptr;
      const InflightInsn* producer = nullptr;
    };
    std::array<Source, 4> sources;
    unsigned source_count = 0;
    if (valid) {
      if (info->reads_ra) sources[source_count++] = {d.ra, &operands.ra};
      if (info->reads_rb) sources[source_count++] = {d.rb, &operands.rb};
      if (info->reads_rc) sources[source_count++] = {d.rc, &operands.rc};
      if (info->reads_rt) sources[source_count++] = {d.rt, &operands.rt};
    }
    for (unsigned s = 0; s < source_count; ++s) {
      Source& src = sources[s];
      for (std::size_t i = p.inflight.size(); i-- > 0;) {
        const InflightInsn& in = p.inflight.at(i);
        if (!in.result.write_rt || in.insn.rt != src.reg) continue;
        if (in.age < in.latency) {
          stall({StallReason::RawHazard, src.reg}, id, pipe);
          return;
        }
        src.producer = &in;
        break;
      }
      *src.value = src.producer != nullptr ? src.producer->result.rt : spe.gpr[src.reg];
    }
    // assumed: FPSCR is not forwarded. fscrrd waits for every instruction that
    // changes it; the others that read it wait for fscrwr.
    if (valid && info->unit == Unit::FPD) {
      for (std::size_t i = 0; i < p.inflight.size(); ++i) {
        const ExecResult& r = p.inflight.at(i).result;
        if (r.write_fpscr || (d.op == Opcode::i_fscrrd && r.fpscr != Vec128{})) {
          stall({StallReason::RawHazard, kNumGprs}, id, pipe);
          return;
        }
      }
    }

    ExecResult r = execute(d, operands, make_context(spe, pc, options));

    // --- Synchronization waits ---
    if (d.op == Opcode::i_sync && !p.inflight.empty()) {
      stall({StallReason::Sync}, id, pipe);
      return;
    }
    if (d.op == Opcode::i_dsync) {
      for (std::size_t i = 0; i < p.inflight.size(); ++i) {
        const InflightInsn& in = p.inflight.at(i);
        if (in.result.mem != MemOp::None && in.age < in.latency) {
          stall({StallReason::Sync}, id, pipe);
          return;
        }
      }
    }

    // --- Branch hint for this address ---
    bool hinted = false;
    if (p.hint.armed && p.hint.trigger == pc && r.is_branch && group != p.flushed_group) {
      const bool close = p.arrival_cycle - p.hint.issued < timing::kHintMinCycles ||
                         group - p.hint.group - 1 < timing::kHintMinPairs;
      const auto report = [&](HintPhase phase) {
        emit(Component::Hbr, EventKind::HintState,
             {static_cast<std::uint64_t>(phase), p.hint.trigger, p.hint.target, 0}, id);
      };
      if (close) {
        report(HintPhase::Ignored);
      } else if (p.ilb.target.state != LineState::Valid) {
        report(HintPhase::Stall);
        stall({StallReason::HintStall}, id, pipe);
        return;
      } else {
        hinted = true;
      }
    }

    // --- Channel writes follow older loads and stores ---
    // A write can start the MFC or tell the PPE that data is ready, so it waits
    // until every earlier access has reached the array (assumed).
    if (r.channel_op == ChannelOp::Write) {
      for (std::size_t i = 0; i < p.inflight.size(); ++i) {
        const InflightInsn& in = p.inflight.at(i);
        if (in.result.mem != MemOp::None && in.age + 1u < timing::kLsArrayStage) {
          stall({StallReason::Sync, r.channel}, id, pipe);
          return;
        }
      }
    }

    // --- Local Store port ---
    if (r.mem != MemOp::None) {
      const LsClient client = r.mem == MemOp::Load ? LsClient::Load : LsClient::Store;
      if (!port_request(client, r.address, 16, r.mem == MemOp::Store, id.seq)) {
        stall({StallReason::LsBusy}, id, pipe);
        return;
      }
    }

    // --- Channel ---
    if (r.channel_op != ChannelOp::None) {
      // The event status, mask and acknowledge channels count as one.
      std::uint64_t& last = p.channel_issued[r.channel <= 2 ? 0 : r.channel];
      if (last != 0 && ctx.cycle - (last - 1) <= timing::kChannelRetryWindow) {
        stall({StallReason::ChannelRetry, r.channel}, id, pipe);
        p.flush = {true, FlushReason::ChannelRetry, 0, pc};
        last = 0;
        p.arrival_valid = false;
        return;
      }
      if (access_channel(spe, r, id, options) == ChannelStatus::Blocked) {
        stall({StallReason::ChannelBlocked, r.channel}, id, pipe);
        return;
      }
      last = ctx.cycle + 1;
    }

    // --- Issue ---
    if (r.channel_op == ChannelOp::None) end_channel_wait(spe, id, options);
    for (unsigned s = 0; s < source_count; ++s) {
      const Source& src = sources[s];
      // Ports 0..2 feed the even pipe, 3..5 the odd one (spec: six).
      const std::uint64_t port = pipe * 3u + s;
      if (src.producer != nullptr)
        emit(Component::Forward, EventKind::Bypass,
             {src.reg, port, src.producer->id.seq, src.producer->age + 1u}, id);
      else
        emit(Component::RegFile, EventKind::RegRead, {src.reg, port, 0, 0}, id);
    }
    emit(Component::Issue, EventKind::Issue, {pipe, slot, 0, 0}, id,
         slot == 1 ? kIssueDual : std::uint16_t{0});
    apply_interrupt_change(spe, r, id, options);

    int latency = valid ? (edp ? info->edp_latency : info->cell_latency) : 0;
    const int freeze = valid && latency != kLatencyUnsupported
                           ? (edp ? info->edp_stall : info->cell_stall)
                           : 0;
    // assumed: a link branch with no listed latency takes 4, like bisl.
    if (r.write_rt && latency < 1) latency = 4;
    latency = std::max(latency, 1);
    const int depth = static_cast<int>(edp ? timing::kEdpDepth : timing::kCellDepth);
    // Without a register result nothing waits for a longer latency (the hint's
    // 15 is its target fetch, which the front end models).
    if (!r.write_rt) latency = std::min(latency, depth);

    InflightInsn in;
    in.id = id;
    in.insn = d;
    in.result = r;
    in.latency = static_cast<std::uint8_t>(latency);
    in.commit_age = static_cast<std::uint8_t>(std::max(latency, depth) + 1);
    in.stall = static_cast<std::uint8_t>(std::max(freeze, 0));
    in.pipe = static_cast<std::uint8_t>(pipe);
    p.inflight.push(in);
    emit(Component::Pipe, EventKind::StageEnter,
         {pipe, 1, static_cast<std::uint64_t>(latency), 0}, id);

    p.groups = group;
    p.last_issue_pc = pc;
    p.group_open = (pc & 4u) == 0;
    p.arrival_valid = false;
    p.issue_pc = r.next_pc;

    // --- What the instruction does to the front end ---
    if (is_hint(d.op)) {
      if (d.op == Opcode::i_hbr && (d.flags & kFlagP) != 0) {
        p.prefetch_boost = true;  // hbrp
      } else {
        std::uint32_t target = static_cast<std::uint32_t>(d.imm) << 2;
        if (d.op == Opcode::i_hbrr) target += pc;
        if (d.op == Opcode::i_hbr) target = operands.ra.preferred_u32();
        arm_hint(wrap((pc + static_cast<std::uint32_t>(d.hint_offset) * 4u) & ~3u),
                 wrap(target & ~3u), group, id);
      }
    }
    if (r.stop != StopKind::None || (spe.control.priv_cntl & 1u) != 0) {
      p.halting = true;
      return;
    }
    if (d.op == Opcode::i_sync) {
      drop_hint();  // sync also invalidates the branch target buffer
      p.flush = {true, FlushReason::Sync, 0, r.next_pc};
      return;
    }
    if (r.is_branch) {
      const std::uint32_t sequential = wrap(pc + 4);
      const std::uint32_t predicted = hinted ? p.hint.target : sequential;
      if (r.next_pc != predicted) {
        p.flush = {true, FlushReason::Mispredict, 0, r.next_pc};
        return;
      }
      if (hinted) {
        emit(Component::Hbr, EventKind::HintState,
             {static_cast<std::uint64_t>(HintPhase::Hit), p.hint.trigger, p.hint.target, 0}, id);
        if (predicted != sequential) {
          p.group_open = false;
          switch_to_target();
          return;
        }
      }
      if (r.next_pc != sequential) return;
    }
    if (in.stall != 0) {  // nothing dual-issues with double precision on Cell
      if (slot == 0 && (pc & 4u) == 0)
        stall({StallReason::DpFreeze}, next_id(p.issue_pc, 0), 1);
      return;
    }
    // The second instruction must be the odd word of this doubleword.
    if (slot == 0 && (pc & 4u) != 0) return;
    even_issued = pipe == 0;
  }
}

}  // namespace spu::detail
