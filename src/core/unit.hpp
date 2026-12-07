#pragma once

#include <array>
#include <cstdint>

#include "spu/observer.hpp"
#include "spu/state.hpp"

// Shared by the channel, MFC, MMIO and isolation code.
namespace spu::detail {

struct Tracer {
  CycleEventStream* stream = nullptr;
  std::uint8_t spe = kMachineWide;

  void operator()(Component comp, EventKind kind, std::array<std::uint64_t, 4> args,
                  std::uint64_t seq = 0, std::uint16_t flags = 0) const {
    if (stream == nullptr || !stream->enabled()) return;
    CycleEvent e;
    e.comp = comp;
    e.kind = kind;
    e.args = args;
    e.seq = seq;
    e.flags = flags;
    e.spe = spe;
    stream->emit(e);
  }
};

// events.cpp
void raise_events(SPEState& spe, std::uint32_t bits, const Tracer& trace);
void write_event_mask(SPEState& spe, std::uint32_t value);
void write_event_ack(SPEState& spe, std::uint32_t bits, const Tracer& trace);
void write_decrementer(SPEState& spe, std::uint32_t value, const Tracer& trace);

// mfc/queues.cpp
std::uint32_t mfc_queue_free(const MfcState& mfc);
void trace_dma(const Tracer& trace, DmaPhase phase, const MfcCommand& cmd, std::uint64_t ea,
               std::uint32_t lsa, std::uint32_t size, bool proxy);
// The caller has checked that there is room.
void mfc_enqueue(SPEState& spe, MfcCommand cmd, bool proxy, const Tracer& trace);
// Tag groups of a queue with no command outstanding.
std::uint32_t mfc_complete_tags(const MfcState& mfc, bool proxy);
void mfc_write_tag_update(SPEState& spe, std::uint32_t condition, const Tracer& trace);
// Publishes a pending conditional tag status, SPU and proxy.
void mfc_check_queries(SPEState& spe, const Tracer& trace);
void mfc_stall_ack(SPEState& spe, std::uint32_t tag, const Tracer& trace);

}  // namespace spu::detail
