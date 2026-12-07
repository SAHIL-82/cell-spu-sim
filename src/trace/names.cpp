#include <array>

#include "spu/trace.hpp"

namespace spu {
namespace {

template <std::size_t N, typename E>
std::string_view lookup(const std::array<std::string_view, N>& names, E value) {
  const auto i = static_cast<std::size_t>(value);
  return i < N ? names[i] : std::string_view("unknown");
}

constexpr std::array<std::string_view, 19> kComponents{
    "fetch", "ilb",   "hbr",   "issue", "regfile", "forward", "pipe", "branch", "ls",  "channel",
    "event", "dec",   "mfc",   "eib",   "mic",     "mmio",    "iso",  "loader", "diag"};
static_assert(static_cast<std::size_t>(Component::Diag) + 1 == kComponents.size());

constexpr std::array<std::string_view, 48> kKinds{
    "fetch_request", "fetch_beat", "hint_state", "issue", "stall", "reg_read", "bypass",
    "stage_enter", "reg_write", "flush", "ls_grant", "ls_deny", "ls_stage", "channel_read",
    "channel_write", "channel_block", "event_raise", "event_ack", "dec_tick", "dma_state",
    "eib_grant", "eib_hop", "reservation_set", "reservation_lost", "status_change", "warning",
    "segment_load", "pc_set", "insn_execute", "mem_read", "mem_write", "interrupt_enable",
    "fpscr_change", "dec_state", "mfc_faulted", "tag_status", "mmio_read", "mmio_write",
    "iso_transition", "iso_blocked", "interrupt", "eib_command", "eib_deny", "eib_delivered",
    "mic_queued", "mic_grant", "mic_wait", "mic_done"};
// SnoopInvalidate is the last kind and is named below.
static_assert(static_cast<std::size_t>(EventKind::SnoopInvalidate) == kKinds.size());

}  // namespace

std::string_view to_string(Component c) { return lookup(kComponents, c); }
std::string_view to_string(EventKind k) {
  return k == EventKind::SnoopInvalidate ? std::string_view("snoop_invalidate")
                                         : lookup(kKinds, k);
}
std::string_view to_string(StallReason r) {
  static constexpr std::array<std::string_view, 11> names{
      "raw_hazard", "waw_hazard", "pipe_conflict", "dp_freeze",    "ls_busy",
      "channel_blocked", "ilb_empty", "hint_stall", "sync", "branch_flush", "channel_retry"};
  return lookup(names, r);
}
std::string_view to_string(LsClient c) {
  static constexpr std::array<std::string_view, 7> names{
      "none", "dma", "load", "store", "hint_fetch", "flush_fetch", "inline_fetch"};
  return lookup(names, c);
}
std::string_view to_string(HintPhase p) {
  static constexpr std::array<std::string_view, 6> names{"armed", "ready",   "hit",
                                                         "stall", "ignored", "cancelled"};
  return lookup(names, p);
}
std::string_view to_string(FlushReason r) {
  static constexpr std::array<std::string_view, 5> names{"start", "mispredict", "channel_retry",
                                                         "sync", "interrupt"};
  return lookup(names, r);
}
std::string_view to_string(EibBlock b) {
  static constexpr std::array<std::string_view, 6> names{"on_ramp", "off_ramp", "ring_busy",
                                                         "ls_port", "ls_deliver", "command_bus"};
  return lookup(names, b);
}
std::string_view to_string(DmaPhase p) {
  static constexpr std::array<std::string_view, 7> names{
      "enqueue", "start", "list_element", "packet", "stall", "resume", "complete"};
  return lookup(names, p);
}
std::string_view to_string(BusOp op) {
  static constexpr std::array<std::string_view, 8> names{
      "none", "put", "get", "getllar", "putllc", "putlluc", "ppe_read", "ppe_write"};
  return lookup(names, op);
}
std::string_view to_string(WarningCode c) {
  static constexpr std::array<std::string_view, 7> names{
      "unimplemented",    "both_interrupt_bits", "convert_unmodeled",      "bad_mmio_access",
      "bad_tag_update",   "reserved_channel",    "wrong_channel_direction"};
  return lookup(names, c);
}

}  // namespace spu
