// MFC command enqueue, tag-group status and list stall acknowledgment (spec:
// CBEA v1.02 8.4 and 9.3).
#include "../unit.hpp"
#include "spu/system.hpp"

namespace spu {
namespace detail {
namespace {

bool is_immediate_atomic(std::uint16_t opcode) {
  return opcode == 0xD0 || opcode == 0xB4 || opcode == 0xB0;  // getllar, putllc, putlluc
}

void publish_tag_status(SPEState& spe, std::uint32_t status, const Tracer& trace) {
  const bool was_empty = spe.mfc.tag_status.empty();
  spe.mfc.tag_status = {{status}, 1};
  trace(Component::Mfc, EventKind::TagStatus, {status, spe.mfc.tag_mask, 0, 0});
  if (was_empty) raise_events(spe, event::kTg, trace);
}

bool satisfied(std::uint32_t condition, std::uint32_t complete, std::uint32_t mask) {
  return condition == 1 ? (complete & mask) != 0 : (complete & mask) == mask;
}

}  // namespace

std::uint32_t mfc_queue_free(const MfcState& mfc) {
  const std::size_t used = mfc.queue.size() + mfc.atomic.size();
  return used >= kMfcQueueDepth ? 0 : static_cast<std::uint32_t>(kMfcQueueDepth - used);
}

void trace_dma(const Tracer& trace, DmaPhase phase, const MfcCommand& cmd, std::uint64_t ea,
               std::uint32_t lsa, std::uint32_t size, bool proxy) {
  trace(Component::Mfc, EventKind::DmaState,
        {static_cast<std::uint64_t>(phase), cmd.opcode | (std::uint64_t{cmd.tag} << 16), ea,
         lsa | (std::uint64_t{size} << 32)},
        cmd.id, proxy ? 1 : 0);
}

void mfc_enqueue(SPEState& spe, MfcCommand cmd, bool proxy, const Tracer& trace) {
  MfcState& mfc = spe.mfc;
  cmd.id = mfc.next_id++;
  trace_dma(trace, DmaPhase::Enqueue, cmd, (std::uint64_t{cmd.eah} << 32) | cmd.eal, cmd.lsa,
            cmd.size, proxy);
  MfcEntry entry;
  entry.cmd = cmd;
  if (proxy) {
    mfc.proxy_queue.push(entry);
  } else if (!is_immediate_atomic(cmd.opcode)) {
    mfc.queue.push(entry);
  } else if (!mfc.atomic.push(cmd)) {
    mfc.queue_suspended = true;
    mfc.fault = MfcFault::AtomicPending;
    mfc.fault_id = cmd.id;
    trace(Component::Mfc, EventKind::MfcFaulted,
          {static_cast<std::uint64_t>(mfc.fault), cmd.opcode, 0, 0}, cmd.id);
  }
}

std::uint32_t mfc_complete_tags(const MfcState& mfc, bool proxy) {
  std::uint32_t busy = 0;
  const auto mark = [&](const auto& queue) {
    for (std::size_t i = 0; i < queue.size(); ++i) busy |= 1u << (queue.at(i).cmd.tag & 31u);
  };
  if (proxy)
    mark(mfc.proxy_queue);
  else
    mark(mfc.queue);
  return ~busy;
}

void mfc_write_tag_update(SPEState& spe, std::uint32_t condition, const Tracer& trace) {
  MfcState& mfc = spe.mfc;
  const std::uint32_t kind = condition & 3u;
  if (kind == 3) {  // reserved: assumed ignored
    trace(Component::Diag, EventKind::Warning,
          {static_cast<std::uint64_t>(WarningCode::BadTagUpdate), condition, 0, 0});
    return;
  }
  const std::uint32_t complete = mfc_complete_tags(mfc, false);
  if (kind == 0) {  // immediate; cancels a pending conditional request
    mfc.tag_update = 0;
    publish_tag_status(spe, complete & mfc.tag_mask, trace);
  } else {
    mfc.tag_update = kind;
    mfc_check_queries(spe, trace);
  }
}

void mfc_check_queries(SPEState& spe, const Tracer& trace) {
  MfcState& mfc = spe.mfc;
  if (mfc.tag_update != 0) {
    const std::uint32_t complete = mfc_complete_tags(mfc, false);
    if (satisfied(mfc.tag_update, complete, mfc.tag_mask)) {
      mfc.tag_update = 0;
      publish_tag_status(spe, complete & mfc.tag_mask, trace);
    }
  }
  if (mfc.proxy_query_type != 0 &&
      satisfied(mfc.proxy_query_type, mfc_complete_tags(mfc, true), mfc.proxy_query_mask))
    mfc.proxy_query_type = 0;
}

void mfc_stall_ack(SPEState& spe, std::uint32_t tag, const Tracer& trace) {
  for (std::size_t i = 0; i < spe.mfc.queue.size(); ++i) {
    MfcEntry& e = spe.mfc.queue.at(i);
    if (e.stage != MfcStage::StallNotify || (e.cmd.tag & 31u) != tag) continue;
    e.stage = MfcStage::ListFetch;
    trace_dma(trace, DmaPhase::Resume, e.cmd, e.ea, e.list_addr, e.list_left, false);
  }
}

}  // namespace detail

void mfc_purge(System& system, unsigned index) {
  MfcState& mfc = system.spes[index].mfc;
  mfc.queue = {};
  mfc.proxy_queue = {};
  mfc.atomic = {};
  mfc.atomic_issued = false;
  mfc.outstanding = 0;
  ++system.spes[index].mfc_epoch;
  mfc.staged = {};
  mfc.proxy_staged = {};
  mfc.proxy_step = 0;
  mfc.tag_update = 0;
  mfc.proxy_query_type = 0;
  mfc.queue_suspended = false;
  mfc.proxy_suspended = false;
  mfc.fault = MfcFault::None;
  mfc.fault_id = 0;
}

}  // namespace spu
