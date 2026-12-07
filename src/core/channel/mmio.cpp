// The PPE's view of an SPE (spec: CBEA v1.02 chapters 8 and 16; ref:
// mmio.tsv). 64-bit privilege 2 registers are accessed by their low word.
#include "../unit.hpp"
#include "spu/system.hpp"

namespace spu {
namespace {

using detail::Tracer;

// Problem state.
constexpr std::uint32_t kMssync = 0x0, kLsaReg = 0x3004, kEahReg = 0x3008, kEalReg = 0x300C,
                        kSizeTag = 0x3010, kCmdStatus = 0x3014, kQStatus = 0x3104,
                        kQueryType = 0x3204, kQueryMask = 0x321C, kTagStatusReg = 0x322C,
                        kOutMbox = 0x4004, kInMbox = 0x400C, kMboxStat = 0x4014,
                        kRunCntl = 0x401C, kStatus = 0x4024, kNpc = 0x4034, kSig1 = 0x1400C,
                        kSig2 = 0x1C00C;
// Privilege 2.
constexpr std::uint32_t kOutIntrMbox = 0x4000, kPrivCntl = 0x4040, kLslr = 0x4058,
                        kChnlIndex = 0x4060, kChnlCnt = 0x4068, kChnlData = 0x4070,
                        kCfg = 0x4078;

// SPU_PrivCntl bits.
constexpr std::uint32_t kSingleStepMode = 1, kAttention = 2, kLoadEnable = 4;

// Positions in the proxy enqueue sequence, which must go up in address order.
enum ProxyStep : std::uint32_t { kIdle, kHaveLsa, kHaveEah, kHaveEal, kHaveSize, kHaveCmd };

struct Port {
  System& system;
  unsigned index;
  SPEState& spe;
  Tracer trace;

  bool isolated() const { return spe.isolation != IsolationPhase::Normal; }
  bool running() const { return (spe.status & status::kRunning) != 0; }

  void set_status(std::uint32_t value) {
    if (value == spe.status) return;
    trace(Component::Mmio, EventKind::StatusChange, {spe.status, value, 0, 0});
    spe.status = value;
  }
  void set_phase(IsolationPhase phase, std::uint32_t status_value) {
    trace(Component::Iso, EventKind::IsoTransition,
          {static_cast<std::uint64_t>(spe.isolation), static_cast<std::uint64_t>(phase),
           status_value, 0});
    spe.isolation = phase;
    set_status(status_value);
  }

  void run_control(std::uint32_t value) {
    const std::uint32_t request = value & 3u;
    spe.control.run_cntl = request;
    const IsolationPhase phase = spe.isolation;
    switch (request) {
      case 0:  // no supervisory pause of an isolated SPU
        if (phase != IsolationPhase::Normal) break;
        if (spe.pipeline_active && running())
          spe.stop_requested = true;
        else
          set_status(spe.status & ~status::kRunning);
        break;
      case 1:
        spe.stop_requested = false;
        if (!running() &&
            (phase == IsolationPhase::Normal || phase == IsolationPhase::Isolated))
          set_status((spe.status & status::kIsolated) | status::kRunning);
        break;
      case 2:  // isolation exit; also how a running isolated task is cancelled
        if (phase != IsolationPhase::Normal && phase != IsolationPhase::Exiting)
          set_phase(IsolationPhase::Exiting,
                    status::kIsolatedExitStatus | status::kIsolated | status::kRunning);
        break;
      case 3:  // isolation load
        if ((spe.control.priv_cntl & kLoadEnable) != 0 && !running() &&
            (phase == IsolationPhase::Normal || phase == IsolationPhase::Isolated)) {
          spe.ls.set_lslr(kDefaultLslr);
          set_phase(IsolationPhase::Loading,
                    status::kIsolatedLoadStatus | status::kIsolated | status::kRunning);
        }
        break;
    }
  }

  void signal(ChannelFifo<1>& s, bool or_mode, std::uint32_t value, std::uint32_t bit) {
    const bool was_empty = s.empty();
    s.data[0] = or_mode ? (s.data[0] | value) : value;
    s.count = 1;
    if (was_empty) detail::raise_events(spe, bit, trace);
  }

  std::uint32_t command_status() {
    MfcState& m = spe.mfc;
    const bool sequence = m.proxy_step == kHaveCmd;
    const bool room = !m.proxy_queue.full();
    if (sequence && room) {
      detail::mfc_enqueue(spe, m.proxy_staged, true, trace);
      m.proxy_staged = {};
      m.proxy_step = kIdle;
      return 0;
    }
    return (sequence ? 0u : 1u) | (room ? 0u : 2u);
  }

  void sequence(bool in_order, std::uint32_t step) {
    spe.mfc.proxy_step = in_order ? step : static_cast<std::uint32_t>(kIdle);
  }

  // --- SPU channel access facility -------------------------------------------
  ChannelFifo<1>* single(std::uint32_t channel) {
    switch (channel) {
      case 3: return &spe.channels.signal1;
      case 4: return &spe.channels.signal2;
      case 24: return &spe.mfc.tag_status;
      case 25: return &spe.mfc.list_stall_status;
      case 27: return &spe.mfc.atomic_status;
      default: return nullptr;
    }
  }
  std::uint32_t* channel_slot() {
    const std::uint32_t channel = spe.control.channel_index;
    if (channel == 0) return &spe.events.pending;  // unmasked
    if (channel == 1) return &spe.events.mask;
    if (auto* s = single(channel)) return &s->data[0];
    if (channel == 29 && spe.control.channel_cursor < kInMboxDepth)
      return &spe.channels.in_mbox.data[spe.control.channel_cursor++];
    return nullptr;
  }
  std::uint32_t channel_count() {
    const std::uint32_t channel = spe.control.channel_index;
    if (channel == 0) return spe.events.count;
    if (auto* s = single(channel)) return s->count;
    if (channel == 29) return spe.channels.in_mbox.count;
    if (channel == 28) return spe.channels.out_mbox.empty() ? 1 : 0;
    if (channel == 30) return spe.channels.out_intr_mbox.empty() ? 1 : 0;
    return 0;
  }
  void set_channel_count(std::uint32_t value) {
    const std::uint32_t channel = spe.control.channel_index;
    if (channel == 0) spe.events.count = value != 0;
    if (auto* s = single(channel)) s->count = value != 0;
    if (channel == 29)
      spe.channels.in_mbox.count = value < kInMboxDepth ? value
                                                        : static_cast<std::uint32_t>(kInMboxDepth);
    if (channel == 28) spe.channels.out_mbox.count = value == 0;
    if (channel == 30) spe.channels.out_intr_mbox.count = value == 0;
  }

  void bad(std::uint32_t offset) {
    trace(Component::Diag, EventKind::Warning,
          {static_cast<std::uint64_t>(WarningCode::BadMmioAccess), offset, 0, 0});
  }

  std::uint32_t read_problem(std::uint32_t offset) {
    ChannelState& ch = spe.channels;
    MfcState& m = spe.mfc;
    switch (offset) {
      case kMssync: return m.ms_sync_mmio_pending ? 1 : 0;
      case kCmdStatus: return command_status();
      case kQStatus: {
        const auto free =
            static_cast<std::uint32_t>(kMfcProxyQueueDepth - m.proxy_queue.size());
        return (m.proxy_queue.empty() ? 0x80000000u : 0u) | free;
      }
      case kQueryType: return m.proxy_query_type;
      case kQueryMask: return m.proxy_query_mask;
      case kTagStatusReg: return detail::mfc_complete_tags(m, true) & m.proxy_query_mask;
      case kOutMbox: {
        if (ch.out_mbox.empty()) return 0;  // undefined: assumed zero
        const std::uint32_t value = ch.out_mbox.pop();
        detail::raise_events(spe, event::kLe, trace);
        return value;
      }
      case kMboxStat:
        return (ch.out_intr_mbox.count << 16) |
               (static_cast<std::uint32_t>(kInMboxDepth - ch.in_mbox.size()) << 8) |
               ch.out_mbox.count;
      case kRunCntl: return spe.control.run_cntl;
      case kStatus: return spe.status;
      case kNpc:
        if (isolated()) return 0;
        return (spe.pc & spe.ls.lslr() & ~3u) | (spe.interrupts_enabled ? 1u : 0u);
      case kSig1: return ch.signal1.empty() ? 0 : ch.signal1.front();
      case kSig2: return ch.signal2.empty() ? 0 : ch.signal2.front();
      default: bad(offset); return 0;
    }
  }

  void write_problem(std::uint32_t offset, std::uint32_t value) {
    ChannelState& ch = spe.channels;
    MfcState& m = spe.mfc;
    MfcCommand& p = m.proxy_staged;
    switch (offset) {
      case kMssync: m.ms_sync_mmio_pending = true; break;
      case kLsaReg:
        p = {};
        p.lsa = value;
        m.proxy_step = kHaveLsa;
        break;
      case kEahReg:
        p.eah = value;
        sequence(m.proxy_step == kHaveLsa, kHaveEah);
        break;
      case kEalReg:
        p.eal = value;
        sequence(m.proxy_step == kHaveLsa || m.proxy_step == kHaveEah, kHaveEal);
        break;
      case kSizeTag:
        p.size = value >> 16;
        p.tag = value & 0xFFFFu;
        sequence(m.proxy_step == kHaveEal, kHaveSize);
        break;
      case kCmdStatus:
        p.tclass = static_cast<std::uint8_t>(value >> 24);
        p.rclass = static_cast<std::uint8_t>(value >> 16);
        p.opcode = static_cast<std::uint16_t>(value);
        sequence(m.proxy_step == kHaveSize, kHaveCmd);
        break;
      case kQueryType:
        m.proxy_query_type = (value & 3u) == 3 ? 0 : value & 3u;
        detail::mfc_check_queries(spe, trace);
        break;
      case kQueryMask: m.proxy_query_mask = value; break;
      case kInMbox: {
        const bool was_empty = ch.in_mbox.empty();
        // A full mailbox loses its most recently written entry.
        if (!ch.in_mbox.push(value)) ch.in_mbox.data[kInMboxDepth - 1] = value;
        if (was_empty) detail::raise_events(spe, event::kMb, trace);
        break;
      }
      case kRunCntl: run_control(value); break;
      case kNpc:
        if (!isolated() && !running()) {
          spe.pc = value & spe.ls.lslr() & ~3u;
          spe.interrupts_enabled = (value & 1u) != 0;
        }
        break;
      case kSig1: signal(ch.signal1, (spe.control.cfg & 1u) != 0, value, event::kS1); break;
      case kSig2: signal(ch.signal2, (spe.control.cfg & 2u) != 0, value, event::kS2); break;
      default: bad(offset); break;
    }
  }

  std::uint32_t read_privilege2(std::uint32_t offset) {
    switch (offset) {
      case kOutIntrMbox: {
        auto& mbox = spe.channels.out_intr_mbox;
        if (mbox.empty()) return 0;
        const std::uint32_t value = mbox.pop();
        detail::raise_events(spe, event::kMe, trace);
        return value;
      }
      case kPrivCntl: return spe.control.priv_cntl;
      case kLslr: return spe.ls.lslr();
      case kChnlIndex: return spe.control.channel_index;
      case kChnlCnt: return isolated() ? 0 : channel_count();
      case kChnlData: {
        const std::uint32_t* slot = isolated() ? nullptr : channel_slot();
        return slot != nullptr ? *slot : 0;
      }
      case kCfg: return spe.control.cfg;
      default: bad(offset); return 0;
    }
  }

  // While isolated, single step, the limit register and channel inspection are
  // disabled.
  void write_privilege2(std::uint32_t offset, std::uint32_t value) {
    switch (offset) {
      case kPrivCntl: {
        std::uint32_t keep = value & (kSingleStepMode | kLoadEnable);
        if (isolated()) keep &= ~kSingleStepMode;
        spe.control.priv_cntl = keep;
        if ((value & kAttention) != 0) detail::raise_events(spe, event::kA, trace);
        break;
      }
      case kLslr:
        if (!isolated()) spe.ls.set_lslr(value);
        break;
      case kChnlIndex:
        spe.control.channel_index = value;
        spe.control.channel_cursor = 0;
        break;
      case kChnlCnt:
        if (!isolated()) set_channel_count(value);
        break;
      case kChnlData:
        if (!isolated()) {
          if (std::uint32_t* slot = channel_slot()) *slot = value;
        }
        break;
      case kCfg: spe.control.cfg = value & 3u; break;
      default: bad(offset); break;
    }
  }
};

Port port(System& system, unsigned index) {
  return {system, index, system.spes[index],
          {system.events, static_cast<std::uint8_t>(index)}};
}

}  // namespace

std::uint32_t mmio_read(System& system, unsigned spe, MmioArea area, std::uint32_t offset) {
  Port p = port(system, spe);
  const std::uint32_t value =
      area == MmioArea::Problem ? p.read_problem(offset) : p.read_privilege2(offset);
  p.trace(Component::Mmio, EventKind::MmioRead,
          {static_cast<std::uint64_t>(area), offset, value, 0});
  return value;
}

void mmio_write(System& system, unsigned spe, MmioArea area, std::uint32_t offset,
                std::uint32_t value) {
  Port p = port(system, spe);
  p.trace(Component::Mmio, EventKind::MmioWrite,
          {static_cast<std::uint64_t>(area), offset, value, 0});
  if (area == MmioArea::Problem)
    p.write_problem(offset, value);
  else
    p.write_privilege2(offset, value);
}

}  // namespace spu
