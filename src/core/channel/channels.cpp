// Channel reads, writes and counts (spec: CBEA v1.02 chapter 9; ref:
// channels.tsv). Illegal accesses behave as on retail Cell processors (Handbook
// 17.1.3), not as in the ISA, which stops the SPU: rdch of a reserved or
// write-only channel gives 0, wrch to a reserved or read-only channel is
// dropped, and each emits a warning event. Neither blocks.
#include "spu/channels.hpp"

#include "../unit.hpp"

namespace spu {
namespace {

enum Channel : unsigned {
  kRdEventStat = 0, kWrEventMask = 1, kWrEventAck = 2, kRdSigNotify1 = 3, kRdSigNotify2 = 4,
  kWrDec = 7, kRdDec = 8, kWrMSSyncReq = 9, kRdEventMask = 11, kRdTagMask = 12,
  kRdMachStat = 13, kWrSRR0 = 14, kRdSRR0 = 15, kLSA = 16, kEAH = 17, kEAL = 18, kSize = 19,
  kTagID = 20, kCmd = 21, kWrTagMask = 22, kWrTagUpdate = 23, kRdTagStat = 24,
  kRdListStallStat = 25, kWrListStallAck = 26, kRdAtomicStat = 27, kWrOutMbox = 28,
  kRdInMbox = 29, kWrOutIntrMbox = 30,
};

constexpr bool is_reserved(unsigned channel) {
  return channel == 5 || channel == 6 || channel == 10 || channel > kWrOutIntrMbox;
}

}  // namespace

void ChannelUnit::warn_illegal(unsigned channel, std::uint32_t value, bool write) const {
  const WarningCode code =
      is_reserved(channel) ? WarningCode::ReservedChannel : WarningCode::WrongChannelDirection;
  detail::Tracer{events_, spe_}(
      Component::Channel, EventKind::Warning,
      {static_cast<std::uint64_t>(code), channel, value, write ? 1u : 0u});
}

std::uint32_t ChannelUnit::count(const SPEState& spe, unsigned channel) const {
  switch (channel) {
    case kRdEventStat: return spe.events.count;
    case kRdSigNotify1: return spe.channels.signal1.count;
    case kRdSigNotify2: return spe.channels.signal2.count;
    case kWrMSSyncReq: return spe.mfc.ms_sync_pending ? 0 : 1;
    case kCmd: return detail::mfc_queue_free(spe.mfc);
    case kRdTagStat: return spe.mfc.tag_status.count;
    case kRdListStallStat: return spe.mfc.list_stall_status.count;
    case kRdAtomicStat: return spe.mfc.atomic_status.count;
    case kWrOutMbox: return spe.channels.out_mbox.empty() ? 1 : 0;
    case kRdInMbox: return spe.channels.in_mbox.count;
    case kWrOutIntrMbox: return spe.channels.out_intr_mbox.empty() ? 1 : 0;
    case 5: case 6: case 10: return 0;
    default: return channel <= kWrOutIntrMbox ? 1 : 0;
  }
}

ChannelStatus ChannelUnit::read(SPEState& spe, unsigned channel, std::uint32_t& value) {
  const auto take = [&](auto& fifo) {
    if (fifo.empty()) return ChannelStatus::Blocked;
    value = fifo.pop();
    return ChannelStatus::Ok;
  };
  switch (channel) {
    case kRdEventStat:
      if (spe.events.count == 0) return ChannelStatus::Blocked;
      value = spe.events.pending & spe.events.mask;
      spe.events.count = 0;
      return ChannelStatus::Ok;
    case kRdSigNotify1: return take(spe.channels.signal1);
    case kRdSigNotify2: return take(spe.channels.signal2);
    case kRdDec: value = spe.decrementer.value; return ChannelStatus::Ok;
    case kRdEventMask: value = spe.events.mask; return ChannelStatus::Ok;
    case kRdTagMask: value = spe.mfc.tag_mask; return ChannelStatus::Ok;
    case kRdMachStat:
      value = (spe.interrupts_enabled ? 1u : 0u) |
              ((spe.status & status::kIsolated) != 0 ? 2u : 0u);
      return ChannelStatus::Ok;
    case kRdSRR0: value = spe.srr0; return ChannelStatus::Ok;
    case kRdTagStat: return take(spe.mfc.tag_status);
    case kRdListStallStat: return take(spe.mfc.list_stall_status);
    case kRdAtomicStat: return take(spe.mfc.atomic_status);
    case kRdInMbox: return take(spe.channels.in_mbox);
    default:
      value = 0;
      warn_illegal(channel, 0, false);
      return ChannelStatus::Ok;
  }
}

ChannelStatus ChannelUnit::write(SPEState& spe, unsigned channel, std::uint32_t value) {
  const detail::Tracer trace{events_, spe_};
  MfcState& mfc = spe.mfc;
  switch (channel) {
    case kWrEventMask: detail::write_event_mask(spe, value); break;
    case kWrEventAck: detail::write_event_ack(spe, value & event::kAll, trace); break;
    case kWrDec: detail::write_decrementer(spe, value, trace); break;
    case kWrMSSyncReq:
      if (mfc.ms_sync_pending) return ChannelStatus::Blocked;
      mfc.ms_sync_pending = true;
      break;
    case kWrSRR0: spe.srr0 = value; break;
    case kLSA: mfc.staged.lsa = value; break;
    case kEAH: mfc.staged.eah = value; break;
    case kEAL: mfc.staged.eal = value; break;
    case kSize: mfc.staged.size = value; break;
    case kTagID: mfc.staged.tag = value; break;
    case kCmd: {
      if (detail::mfc_queue_free(mfc) == 0) return ChannelStatus::Blocked;
      MfcCommand cmd = mfc.staged;
      cmd.tclass = static_cast<std::uint8_t>(value >> 24);
      cmd.rclass = static_cast<std::uint8_t>(value >> 16);
      cmd.opcode = static_cast<std::uint16_t>(value);
      mfc.staged = {};  // parameters do not persist; EAH reverts to 0
      detail::mfc_enqueue(spe, cmd, false, trace);
      break;
    }
    case kWrTagMask: mfc.tag_mask = value; break;
    case kWrTagUpdate: detail::mfc_write_tag_update(spe, value, trace); break;
    case kWrListStallAck: detail::mfc_stall_ack(spe, value & 31u, trace); break;
    case kWrOutMbox:
      if (!spe.channels.out_mbox.push(value)) return ChannelStatus::Blocked;
      break;
    case kWrOutIntrMbox:  // also the PPE interrupt; there is no PPE to deliver it to
      if (!spe.channels.out_intr_mbox.push(value)) return ChannelStatus::Blocked;
      break;
    default: warn_illegal(channel, value, true); break;
  }
  return ChannelStatus::Ok;
}

}  // namespace spu
