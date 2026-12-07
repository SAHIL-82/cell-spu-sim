// The Memory Interface Controller: one queue for reads and writes, one 128-byte
// bandwidth slot per 16 cycles (spec: 25.6 GB/s), then a configurable number of
// DRAM access stages.
//
// assumed: first in, first out; a short transfer takes a whole slot; a read
// samples memory and a write changes it at the end of the access. An atomic
// store has already taken effect at its coherence point, so it needs only the
// slot.
#include "interconnect.hpp"

namespace spu::detail {
namespace {

bool is_write(BusOp op) {
  return op == BusOp::Put || op == BusOp::Putllc || op == BusOp::Putlluc || op == BusOp::PpeWrite;
}

std::size_t depth(const InterconnectState& s) {
  std::size_t n = 0;
  for (const Packet& p : s.packets) n += p.stage == PacketStage::MicQueue;
  return n;
}

}  // namespace

void Bus::enter_mic(Packet& p) {
  p.stage = PacketStage::MicQueue;
  p.since = context.cycle;
  p.order = state.next_order++;
  emit(p, EventKind::MicQueued,
       {p.request.ea, p.request.bytes, depth(state), is_write(p.request.op) ? 1u : 0u},
       Component::Mic);
}

void Bus::mic_arbitrate() {
  Packet* first = nullptr;
  for (Packet& p : state.packets)
    if (p.stage == PacketStage::MicQueue && (first == nullptr || p.order < first->order))
      first = &p;
  if (first == nullptr) return;
  if (state.mic_free > context.cycle) {
    emit(*first, EventKind::MicWait, {depth(state), state.mic_free, 0, 0}, Component::Mic);
    return;
  }
  state.mic_free = context.cycle + timing::kMicSlot;
  const BusOp op = first->request.op;
  emit(*first, EventKind::MicGrant,
       {first->request.ea, first->request.bytes, depth(state), is_write(op) ? 1u : 0u},
       Component::Mic);
  if (op == BusOp::Putllc || op == BusOp::Putlluc) return complete(*first);
  first->stage = PacketStage::Dram;
  first->age = 0;
}

void Bus::advance_dram(Packet& p) {
  if (++p.age < context.config.dram_latency) return;
  const BusOp op = p.request.op;
  emit(p, EventKind::MicDone, {p.request.ea, p.request.bytes, is_write(op) ? 1u : 0u, 0},
       Component::Mic);
  if (is_write(op)) return complete(p);
  // getllar's data was taken at its coherence point.
  if (op == BusOp::Get) mfc_read_source(system, p.request, p.data);
  p.stage = PacketStage::RingWait;
  p.since = context.cycle;
}

}  // namespace spu::detail
