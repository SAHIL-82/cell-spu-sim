#include "debugger.hpp"

#include <algorithm>
#include <charconv>
#include <istream>
#include <optional>
#include <ostream>
#include <sstream>

namespace spu::cli {
namespace {

std::string hex(std::uint64_t v, unsigned width = 5) {
  static constexpr char digits[] = "0123456789abcdef";
  std::string s;
  while (v != 0 || s.size() < width) {
    s.insert(s.begin(), digits[v & 15u]);
    v >>= 4;
  }
  return "0x" + s;
}

std::string quad(const Vec128& v) {
  std::string s;
  for (unsigned i = 0; i < 4; ++i) s += (i != 0 ? " " : "") + hex(v.u32(i), 8).substr(2);
  return s;
}

// Decimal, or hexadecimal with 0x.
std::optional<std::uint64_t> number(std::string_view text) {
  int base = 10;
  if (text.starts_with("0x") || text.starts_with("0X")) {
    base = 16;
    text.remove_prefix(2);
  }
  std::uint64_t v = 0;
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), v, base);
  if (text.empty() || error != std::errc{} || end != text.data() + text.size())
    return std::nullopt;
  return v;
}

constexpr const char* kHelp =
    "  step-cycle [N] | sc        advance N clock cycles (default 1)\n"
    "  step-insn [N] [spe] | si   clock until spe retires N more instructions\n"
    "  run [N]                    run to idle, a breakpoint or N cycles\n"
    "  break [pc]                 stop when pc issues on any SPE; no pc lists them\n"
    "  delete <pc>                remove a breakpoint\n"
    "  inspect-pipe [spe]         pipes, scoreboard, forwarding, stalls\n"
    "  inspect-ls [spe]           LS pipeline, arbiter, ILB, branch target and hint\n"
    "  inspect-mfc [spe]          DMA queues, tags, channels, mailboxes, events\n"
    "  inspect-eib                rings, packets, ramps, MIC\n"
    "  inspect-regs [spe] [rN | rN..rM]...   registers (default: the non-zero ones)\n"
    "  disasm [spe] [addr] [count]\n"
    "  quit\n";

const char* stage_name(const LsAccess& a) {
  // spec: the read stages. The write pipeline's four stages are numbered.
  static constexpr std::array<const char*, 6> read{"memdec",    "bank_dist",  "wordline",
                                                   "sense_amp", "read_latch", "writeback"};
  static constexpr std::array<const char*, 4> write{"write1", "write2", "write3", "write4"};
  const unsigned i = a.stage == 0 ? 0u : a.stage - 1u;
  if (a.write) return write[std::min<unsigned>(i, 3)];
  return read[std::min<unsigned>(i, 5)];
}

const char* packet_stage(PacketStage s) {
  static constexpr std::array<const char*, 9> names{"command-wait", "command", "mic-queue",
                                                    "dram",         "ls-read", "ring-wait",
                                                    "ring",         "ls-wait", "done"};
  return names[static_cast<std::size_t>(s)];
}

const char* bus_op(BusOp op) {
  static constexpr std::array<const char*, 8> names{
      "none", "put", "get", "getllar", "putllc", "putlluc", "ppe-read", "ppe-write"};
  return names[static_cast<std::size_t>(op)];
}

const char* element_name(unsigned position) {
  static constexpr std::array<const char*, 12> names{
      "IOIF0", "SPE6", "SPE4", "SPE2", "SPE0", "MIC", "PPE", "SPE1", "SPE3", "SPE5", "SPE7",
      "IOIF1"};
  return position < names.size() ? names[position] : "?";
}

const char* mfc_stage(MfcStage s) {
  static constexpr std::array<const char*, 5> names{"queued", "list-fetch", "transfer", "drain",
                                                    "stall-notify"};
  return names[static_cast<std::size_t>(s)];
}

}  // namespace

Debugger::Debugger(Machine& machine, std::ostream& out, std::uint64_t max_cycles)
    : m_(machine), out_(out), max_cycles_(max_cycles), first_cycle_(machine.cycle()) {
  m_.add_observer(*this);
}

void Debugger::on_cycle_begin(std::uint64_t) {
  last_.clear();
  in_cycle_ = true;
}
void Debugger::on_event(const CycleEvent& e) {
  if (!in_cycle_) return;  // host actions between cycles
  last_.push_back(e);
  if (e.kind == EventKind::InsnExecute && e.spe < kMaxSpes) ++retired_[e.spe];
  if (e.kind == EventKind::MicGrant) ++mic_grants_;
}
void Debugger::on_cycle_end(std::uint64_t) { in_cycle_ = false; }

bool Debugger::idle() const {
  for (unsigned i = 0; i < m_.spe_count(); ++i) {
    const SPEState& s = m_.spe(i);
    if ((s.status & status::kRunning) != 0 || !m_.pipeline(i).inflight.empty()) return false;
    if (!s.mfc.queue.empty() || !s.mfc.proxy_queue.empty() || !s.mfc.atomic.empty()) return false;
  }
  return m_.interconnect().packets.empty();
}

void Debugger::step() { m_.step_cycle(); }

Debugger::Halt Debugger::run(std::uint64_t limit) {
  for (std::uint64_t k = 0; k < limit; ++k) {
    if (idle()) return Halt::Idle;
    if (m_.cycle() >= max_cycles_) return Halt::MaxCycles;
    step();
    for (const CycleEvent& e : last_)
      if (e.kind == EventKind::Issue && breakpoints_.contains(e.pc)) {
        out_ << "breakpoint " << hex(e.pc) << " issued on SPE " << unsigned{e.spe} << "\n";
        return Halt::Breakpoint;
      }
  }
  return idle() ? Halt::Idle : Halt::Limit;
}

void Debugger::report_position() {
  out_ << "cycle " << m_.cycle() << " completed\n";
  for (unsigned i = 0; i < m_.spe_count(); ++i) {
    const SPEState& s = m_.spe(i);
    const PipelineState& p = m_.pipeline(i);
    out_ << "  SPE " << i << ": pc " << hex(s.pc) << " issue-pc " << hex(p.issue_pc)
         << " status " << hex(s.status, 8) << " retired " << retired_[i] << "\n";
  }
  if (idle()) out_ << "  machine is idle\n";
}

void Debugger::inspect_pipe(unsigned spe) {
  const PipelineState& p = m_.pipeline(spe);
  const SPEState& s = m_.spe(spe);
  // The records are as of the end of the last cycle.
  const std::uint64_t last = m_.cycle() == 0 ? 0 : m_.cycle() - 1;
  out_ << "SPE " << spe << " pipelines after cycle " << last << ", issue-pc " << hex(p.issue_pc)
       << "\n";
  for (unsigned pipe = 0; pipe < 2; ++pipe) {
    out_ << (pipe == 0 ? " even pipe\n" : " odd pipe\n");
    bool any = false;
    for (std::size_t i = 0; i < p.inflight.size(); ++i) {
      const InflightInsn& in = p.inflight.at(i);
      if (in.pipe != pipe) continue;
      any = true;
      out_ << "  seq " << in.id.seq << " " << hex(in.id.pc) << "  "
           << disassemble(in.id.raw, in.id.pc, s.ls.lslr()) << "  | stage " << in.age + 1
           << " of " << in.commit_age + 1 << ", " << in.commit_age - in.age
           << " to register-file write\n";
    }
    if (!any) out_ << "  (empty)\n";
  }
  out_ << " scoreboard (first cycle a consumer may issue)\n";
  bool pending = false;
  for (std::size_t i = 0; i < p.inflight.size(); ++i) {
    const InflightInsn& in = p.inflight.at(i);
    if (!in.result.write_rt) continue;
    // A younger writer of the same register supersedes this one.
    bool superseded = false;
    for (std::size_t k = i + 1; k < p.inflight.size(); ++k)
      superseded = superseded || (p.inflight.at(k).result.write_rt &&
                                  p.inflight.at(k).insn.rt == in.insn.rt);
    if (superseded) continue;
    pending = true;
    const std::uint64_t ready = last - in.age + in.latency;
    out_ << "  r" << unsigned{in.insn.rt} << ": cycle " << ready << " (seq " << in.id.seq
         << (in.age >= in.latency ? ", forwardable now)\n" : ")\n");
  }
  if (!pending) out_ << "  no register pending\n";
  if (p.flush.active)
    out_ << " pending flush: " << to_string(p.flush.reason) << " to " << hex(p.flush.target)
         << ", stage " << p.flush.age + 1 << "\n";

  out_ << " cycle " << last << " activity\n";
  bool quiet = true;
  for (const CycleEvent& e : last_) {
    if (e.spe != spe) continue;
    if (e.kind == EventKind::Issue) {
      out_ << "  issued " << (e.args[0] == 0 ? "even " : "odd  ") << hex(e.pc) << "  "
           << disassemble(e.insn, e.pc, s.ls.lslr()) << (e.flags == kIssueDual ? "  (dual)" : "")
           << "\n";
    } else if (e.kind == EventKind::Stall) {
      const auto reason = static_cast<StallReason>(e.args[0]);
      out_ << "  stall " << to_string(reason) << " at " << hex(e.pc);
      if (reason == StallReason::RawHazard)
        out_ << (e.args[2] >= kNumGprs ? std::string(" on FPSCR")
                                       : " on r" + std::to_string(e.args[2]));
      if (reason == StallReason::ChannelBlocked || reason == StallReason::ChannelRetry)
        out_ << " channel " << e.args[2];
      out_ << "\n";
    } else if (e.kind == EventKind::Bypass) {
      out_ << "  bypass r" << e.args[0] << " to port " << e.args[1] << " from seq " << e.args[2]
           << " stage " << e.args[3] << "\n";
    } else {
      continue;
    }
    quiet = false;
  }
  if (quiet) out_ << "  nothing issued or stalled\n";
}

void Debugger::inspect_ls(unsigned spe) {
  const PipelineState& p = m_.pipeline(spe);
  out_ << "SPE " << spe << " Local Store (one new access per cycle; DMA > load/store > fetch)\n";
  out_ << " port winner this cycle: " << to_string(p.port) << "\n";
  for (const CycleEvent& e : last_)
    if (e.spe == spe && e.kind == EventKind::LsDeny)
      out_ << "  denied " << to_string(static_cast<LsClient>(e.args[0])) << " at "
           << hex(e.args[2]) << " (lost to " << to_string(static_cast<LsClient>(e.args[1]))
           << ")\n";
  out_ << " array pipeline\n";
  if (p.ls.empty()) out_ << "  (empty)\n";
  for (std::size_t i = 0; i < p.ls.size(); ++i) {
    const LsAccess& a = p.ls.at(i);
    out_ << "  " << to_string(a.client) << (a.write ? " write " : " read  ") << hex(a.address)
         << " " << a.bytes << " B  stage " << unsigned{a.stage} << "/"
         << (a.write ? timing::kLsWriteStages : timing::kLsReadStages) << " " << stage_name(a)
         << "  sub-arrays " << unsigned{a.subarrays.first} << ".."
         << unsigned{a.subarrays.first} + a.subarrays.count - 1 << " (mapping assumed)\n";
  }
  const auto line_state = [](LineState s) {
    return s == LineState::Empty ? "empty" : s == LineState::Requested ? "requested" : "valid";
  };
  const Ilb& ilb = p.ilb;
  out_ << " ILB issue buffer: "
       << (ilb.issue_valid ? "valid " + hex(ilb.issue_base) : std::string("empty")) << "\n";
  for (std::size_t i = 0; i < ilb.prefetch.size(); ++i)
    out_ << " ILB prefetch " << i << ": " << line_state(ilb.prefetch[i].state)
         << (ilb.prefetch[i].state == LineState::Empty ? std::string()
                                                       : " " + hex(ilb.prefetch[i].base))
         << "\n";
  out_ << " SMBTB: " << line_state(ilb.target.state)
       << (ilb.target.state == LineState::Empty ? std::string() : " " + hex(ilb.target.base))
       << "\n";
  if (p.hint.armed)
    out_ << " HBR: " << (ilb.target.state == LineState::Valid ? "ready" : "fetching")
         << ", branch " << hex(p.hint.trigger) << " -> " << hex(p.hint.target)
         << ", issued cycle " << p.hint.issued << "\n";
  else
    out_ << " HBR: idle\n";
  out_ << " fetches in flight\n";
  if (p.fetches.empty()) out_ << "  (none)\n";
  for (std::size_t i = 0; i < p.fetches.size(); ++i) {
    const FetchOp& f = p.fetches.at(i);
    out_ << "  " << to_string(f.kind) << " " << hex(f.address) << " ";
    if (f.stage == 0)
      out_ << "waiting for the LS port\n";
    else
      out_ << "stage " << unsigned{f.stage} << "/" << timing::kFetchStages << "\n";
  }
}

void Debugger::inspect_mfc(unsigned spe) {
  const SPEState& s = m_.spe(spe);
  const MfcState& q = s.mfc;
  out_ << "SPE " << spe << " MFC\n";
  std::uint32_t busy = 0, proxy_busy = 0;
  const auto queue = [&](const char* name, const auto& entries, std::uint32_t& tags,
                         bool suspended) {
    out_ << " " << name << " queue " << entries.size() << "/" << entries.capacity()
         << (suspended ? " (suspended)" : "") << "\n";
    for (std::size_t i = 0; i < entries.size(); ++i) {
      const MfcEntry& e = entries.at(i);
      tags |= 1u << (e.cmd.tag & 31u);
      out_ << "  id " << e.cmd.id << " op " << hex(e.cmd.opcode, 2) << " tag " << e.cmd.tag
           << " lsa " << hex(e.cmd.lsa) << " eal " << hex(e.cmd.eal, 8) << " size "
           << e.cmd.size << "  " << mfc_stage(e.stage) << ", " << e.in_flight
           << " requests in flight\n";
    }
  };
  queue("SPU", q.queue, busy, q.queue_suspended);
  queue("proxy", q.proxy_queue, proxy_busy, q.proxy_suspended);
  if (!q.atomic.empty())
    out_ << " atomic op " << hex(q.atomic.at(0).opcode, 2) << " eal "
         << hex(q.atomic.at(0).eal, 8) << (q.atomic_issued ? " on the bus\n" : " pending\n");
  if (q.fault != MfcFault::None)
    out_ << " FAULT " << static_cast<unsigned>(q.fault) << " on command " << q.fault_id << "\n";
  out_ << " tag mask " << hex(q.tag_mask, 8) << "  outstanding SPU tags " << hex(busy, 8)
       << "  proxy tags " << hex(proxy_busy, 8) << "\n";
  out_ << " tag status "
       << (q.tag_status.empty() ? std::string("(none)") : hex(q.tag_status.front(), 8))
       << "  pending update condition " << q.tag_update << "\n";
  const ChannelUnit unit;
  out_ << " channel counts:";
  for (const unsigned ch : {0u, 3u, 4u, 9u, 21u, 23u, 24u, 25u, 27u, 28u, 29u, 30u})
    out_ << " " << ch << "=" << unit.count(s, ch);
  out_ << "\n";
  const auto fifo = [&](const char* name, const auto& f) {
    out_ << " " << name << " " << f.size() << "/" << f.capacity() << ":";
    for (std::size_t i = 0; i < f.size(); ++i) out_ << " " << hex(f.data[i], 8);
    out_ << "\n";
  };
  fifo("in mbox", s.channels.in_mbox);
  fifo("out mbox", s.channels.out_mbox);
  fifo("out intr mbox", s.channels.out_intr_mbox);
  fifo("signal 1", s.channels.signal1);
  fifo("signal 2", s.channels.signal2);
  out_ << " events pending " << hex(s.events.pending, 4) << " mask " << hex(s.events.mask, 4)
       << " (pending & mask " << hex(s.events.pending & s.events.mask, 4) << ") count "
       << s.events.count << " interrupts " << (s.interrupts_enabled ? "on" : "off") << "\n";
  out_ << " decrementer " << hex(s.decrementer.value, 8)
       << (s.decrementer.running ? " running\n" : " stopped\n");
  if (s.reservation.valid)
    out_ << " reservation on line " << hex(s.reservation.ea, 8) << "\n";
  else
    out_ << " no reservation\n";
}

void Debugger::inspect_eib() {
  const InterconnectState& s = m_.interconnect();
  const std::uint64_t next = m_.cycle();
  const std::uint64_t ring_now = next / timing::kEibPeriod;
  out_ << "EIB at the start of cycle " << next << " (EIB cycle " << ring_now << ")\n";
  for (unsigned ring = 0; ring < timing::kRings; ++ring) {
    out_ << " " << (ring < 2 ? "CW" : "CCW") << ring % 2 << ":";
    bool any = false;
    for (const Packet& p : s.packets) {
      if (p.stage != PacketStage::Ring || p.ring != ring) continue;
      any = true;
      const unsigned done = std::min<unsigned>(p.age / timing::kEibPeriod, p.hops);
      out_ << " [#" << p.id << " " << element_name(p.source) << "->"
           << element_name(p.destination) << " hop " << done << "/" << unsigned{p.hops}
           << " stage " << p.age << "/"
           << timing::kEibPeriod * (timing::kPacketBeats + p.hops) << "]";
    }
    if (!any) out_ << " idle";
    if (s.ring_free[ring] > ring_now) out_ << "  next start at EIB " << s.ring_free[ring];
    out_ << "\n";
  }
  out_ << " ramps in use (until EIB cycle):";
  for (unsigned e = 0; e < timing::kElements; ++e) {
    if (s.on_ramp_free[e] > ring_now)
      out_ << " " << element_name(e) << " on:" << s.on_ramp_free[e];
    if (s.off_ramp_free[e] > ring_now)
      out_ << " " << element_name(e) << " off:" << s.off_ramp_free[e];
  }
  out_ << "\n packets " << s.packets.size() << "\n";
  for (const Packet& p : s.packets) {
    out_ << "  #" << p.id << " " << bus_op(p.request.op) << " "
         << (p.request.spe == kMachineWide ? std::string("PPE")
                                           : "SPE" + std::to_string(p.request.spe))
         << " ea " << hex(p.request.ea, 8) << " " << p.request.bytes << " B  "
         << packet_stage(p.stage);
    if (p.stage == PacketStage::Command)
      out_ << " " << p.age << "/" << timing::kCommandStages << " (assumed)";
    if (p.stage == PacketStage::Dram) out_ << " " << p.age;
    out_ << "\n";
  }
  for (const CycleEvent& e : last_)
    if (e.kind == EventKind::EibDeny &&
        e.args[0] != static_cast<std::uint64_t>(EibBlock::CommandBus))
      out_ << "  throttled #" << e.seq << ": " << to_string(static_cast<EibBlock>(e.args[0]))
           << "\n";
  std::size_t queued = 0, accessing = 0;
  for (const Packet& p : s.packets) {
    queued += p.stage == PacketStage::MicQueue;
    accessing += p.stage == PacketStage::Dram;
  }
  const std::uint64_t elapsed = next - first_cycle_;
  out_ << " MIC: " << queued << " queued, " << accessing << " in DRAM, next slot at cycle "
       << s.mic_free << "\n";
  out_ << " MIC bandwidth: " << mic_grants_ << " slots of " << timing::kMicSlot
       << " cycles used in " << elapsed << " cycles ("
       << (elapsed == 0 ? 0 : std::min<std::uint64_t>(
                                  100, mic_grants_ * timing::kMicSlot * 100 / elapsed))
       << "%)\n";
}

void Debugger::inspect_regs(unsigned spe, const std::vector<std::string>& which) {
  const SPEState& s = m_.spe(spe);
  out_ << "SPE " << spe << " pc " << hex(s.pc) << " srr0 " << hex(s.srr0) << " SPU_Status "
       << hex(s.status, 8) << "\n FPSCR " << quad(s.fpscr.value()) << "\n";
  const auto print = [&](unsigned r) { out_ << " r" << r << "  " << quad(s.gpr[r]) << "\n"; };
  if (which.empty()) {
    for (unsigned r = 0; r < kNumGprs; ++r)
      if (s.gpr[r] != Vec128{}) print(r);
    return;
  }
  const auto reg = [](std::string_view t) -> std::optional<unsigned> {
    if (t.starts_with("r") || t.starts_with("$")) t.remove_prefix(1);
    const auto v = number(t);
    if (!v || *v >= kNumGprs) return std::nullopt;
    return static_cast<unsigned>(*v);
  };
  for (const std::string& w : which) {
    const std::size_t dots = w.find("..");
    const auto first = reg(std::string_view(w).substr(0, dots));
    const auto last = dots == std::string::npos ? first : reg(std::string_view(w).substr(dots + 2));
    if (!first || !last || *last < *first) {
      out_ << "bad register: " << w << "\n";
      continue;
    }
    for (unsigned r = *first; r <= *last; ++r) print(r);
  }
}

void Debugger::disasm(unsigned spe, std::uint32_t address, unsigned count) {
  const SPEState& s = m_.spe(spe);
  for (unsigned i = 0; i < count; ++i) {
    const std::uint32_t pc = (address + 4 * i) & s.ls.lslr() & ~3u;
    const std::uint32_t word = s.ls.read_u32(pc);
    out_ << (pc == s.pc ? "> " : "  ") << hex(pc) << "  " << hex(word, 8).substr(2) << "  "
         << disassemble(word, pc, s.ls.lslr()) << "\n";
  }
}

bool Debugger::command(const std::string& line) {
  std::istringstream stream(line);
  std::string name;
  stream >> name;
  std::vector<std::string> args;
  for (std::string a; stream >> a;) args.push_back(a);
  if (name.empty()) return true;
  if (name == "quit" || name == "q") return false;

  // Argument i as a number, `fallback` if absent, empty if malformed.
  const auto arg = [&](std::size_t i, std::uint64_t fallback) -> std::optional<std::uint64_t> {
    if (i >= args.size()) return fallback;
    const auto v = number(args[i]);
    if (!v) out_ << "bad number: " << args[i] << "\n";
    return v;
  };
  const auto spe_arg = [&](std::size_t i) -> std::optional<unsigned> {
    const auto v = arg(i, 0);
    if (!v) return std::nullopt;
    if (*v >= m_.spe_count()) {
      out_ << "no SPE " << *v << "\n";
      return std::nullopt;
    }
    return static_cast<unsigned>(*v);
  };

  if (name == "help") {
    out_ << kHelp;
  } else if (name == "step-cycle" || name == "sc") {
    // Unlike run, this clocks an idle machine too.
    if (const auto n = arg(0, 1)) {
      for (std::uint64_t k = 0; k < *n && m_.cycle() < max_cycles_; ++k) step();
      report_position();
    }
  } else if (name == "step-insn" || name == "si") {
    const auto n = arg(0, 1);
    const auto spe = spe_arg(1);
    if (n && spe) {
      // Up to two instructions retire in a cycle, so this can pass the goal by one.
      const std::uint64_t goal = retired_[*spe] + *n;
      while (retired_[*spe] < goal && !idle() && m_.cycle() < max_cycles_) {
        step();
        for (const CycleEvent& e : last_)
          if (e.kind == EventKind::InsnExecute && e.spe == *spe)
            out_ << "retired " << hex(e.pc) << "  "
                 << disassemble(e.insn, e.pc, m_.spe(*spe).ls.lslr()) << "\n";
      }
      report_position();
    }
  } else if (name == "run" || name == "r") {
    if (const auto n = arg(0, ~std::uint64_t{0})) {
      const Halt why = run(*n);
      if (why == Halt::MaxCycles) out_ << "reached --max-cycles\n";
      report_position();
    }
  } else if (name == "break" || name == "b") {
    if (args.empty()) {
      for (const std::uint32_t pc : breakpoints_) out_ << "  " << hex(pc) << "\n";
    } else if (const auto pc = arg(0, 0)) {
      breakpoints_.insert(static_cast<std::uint32_t>(*pc) & kDefaultLslr & ~3u);
      out_ << "breakpoint at " << hex(*pc & kDefaultLslr & ~3u) << "\n";
    }
  } else if (name == "delete") {
    if (const auto pc = arg(0, 0)) breakpoints_.erase(static_cast<std::uint32_t>(*pc) & kDefaultLslr & ~3u);
  } else if (name == "inspect-pipe") {
    if (const auto spe = spe_arg(0)) inspect_pipe(*spe);
  } else if (name == "inspect-ls") {
    if (const auto spe = spe_arg(0)) inspect_ls(*spe);
  } else if (name == "inspect-mfc") {
    if (const auto spe = spe_arg(0)) inspect_mfc(*spe);
  } else if (name == "inspect-eib") {
    inspect_eib();
  } else if (name == "inspect-regs") {
    // A leading plain number is the SPE.
    std::size_t first = !args.empty() && number(args[0]) ? 1 : 0;
    if (const auto spe = first != 0 ? spe_arg(0) : std::optional<unsigned>{0})
      inspect_regs(*spe, {args.begin() + static_cast<std::ptrdiff_t>(first), args.end()});
  } else if (name == "disasm") {
    const auto spe = spe_arg(0);
    if (!spe) return true;
    const auto address = arg(1, m_.spe(*spe).pc);
    const auto count = arg(2, 8);
    if (address && count)
      disasm(*spe, static_cast<std::uint32_t>(*address),
             static_cast<unsigned>(std::min<std::uint64_t>(*count, 4096)));
  } else {
    out_ << "unknown command: " << name << " (try help)\n";
  }
  return true;
}

void Debugger::repl(std::istream& in, bool prompt) {
  std::string line;
  for (;;) {
    if (prompt) out_ << "(spu) " << std::flush;
    if (!std::getline(in, line) || !command(line)) return;
  }
}

}  // namespace spu::cli
