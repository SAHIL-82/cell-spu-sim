// Event facility and decrementer (spec: CBEA v1.02 9.7 and 9.11).
#include "../unit.hpp"
#include "spu/system.hpp"

namespace spu {
namespace detail {

// The status channel's count rises when an enabled status bit goes 0 -> 1.
void raise_events(SPEState& spe, std::uint32_t bits, const Tracer& trace) {
  EventState& e = spe.events;
  const std::uint32_t before = e.pending & e.mask;
  e.pending |= bits & event::kAll;
  if ((e.pending & e.mask & ~before) != 0) e.count = 1;
  trace(Component::Event, EventKind::EventRaise, {bits, e.pending, e.count, 0});
}

void write_event_mask(SPEState& spe, std::uint32_t value) {
  EventState& e = spe.events;
  const std::uint32_t before = e.pending & e.mask;
  e.mask = value & event::kAll;
  if ((e.pending & e.mask & ~before) != 0) e.count = 1;
}

void write_event_ack(SPEState& spe, std::uint32_t bits, const Tracer& trace) {
  EventState& e = spe.events;
  e.pending &= ~bits;
  if ((e.pending & e.mask) != 0) e.count = 1;
  trace(Component::Event, EventKind::EventAck, {bits, e.pending, e.count, 0});
  // Acknowledging Tm while it is disabled stops the decrementer, pending or not.
  if ((bits & event::kTm) != 0 && (e.mask & event::kTm) == 0 && spe.decrementer.running) {
    spe.decrementer.running = false;
    trace(Component::Dec, EventKind::DecState, {spe.decrementer.value, 0, 0, 0});
  }
}

void write_decrementer(SPEState& spe, std::uint32_t value, const Tracer& trace) {
  const bool fell = (spe.decrementer.value >> 31) == 0 && (value >> 31) != 0;
  spe.decrementer = {value, true};
  trace(Component::Dec, EventKind::DecState, {value, 1, 0, 0});
  if (fell) raise_events(spe, event::kTm, trace);
}

}  // namespace detail

void decrementer_tick(System& system, unsigned index) {
  SPEState& spe = system.spes[index];
  if (!spe.decrementer.running) return;
  const detail::Tracer trace{system.events, static_cast<std::uint8_t>(index)};
  const std::uint32_t old = spe.decrementer.value;
  spe.decrementer.value = old - 1u;
  trace(Component::Dec, EventKind::DecTick, {spe.decrementer.value, 1, 0, 0});
  if ((old >> 31) == 0 && (spe.decrementer.value >> 31) != 0)
    detail::raise_events(spe, event::kTm, trace);
}

}  // namespace spu
