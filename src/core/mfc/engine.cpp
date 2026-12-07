// The MFC state machine: command checks, ordering, transfers, lists and atomic
// lock-line commands (spec: CBEA v1.02 chapter 7; ref: mfc_commands.tsv).
//
// assumed: one action per MFC per step; eligible commands are served in
// round-robin order of enqueue; a packet never crosses a 128-byte boundary of
// the effective address. Phase 6 replaces this transport with the EIB.
#include <algorithm>
#include <array>

#include "../unit.hpp"
#include "spu/system.hpp"

namespace spu {
namespace {

using detail::Tracer;

constexpr std::uint16_t kSndsig = 0xA0, kPutlluc = 0xB0, kPutllc = 0xB4, kPutqlluc = 0xB8,
                        kBarrier = 0xC0, kEieio = 0xC8, kSync = 0xCC, kGetllar = 0xD0;
constexpr std::uint32_t kMaxTransfer = 16 * 1024;

constexpr bool is_dma(std::uint16_t op) { return op < 0x80; }
constexpr bool is_get(std::uint16_t op) { return op >= 0x40 && op < 0x80; }
constexpr bool is_sndsig(std::uint16_t op) { return (op & ~3u) == kSndsig; }
constexpr bool is_list(std::uint16_t op) { return is_dma(op) && (op & 4u) != 0; }
constexpr bool is_start(std::uint16_t op) { return is_dma(op) && (op & 8u) != 0; }
constexpr bool is_sync_only(std::uint16_t op) {
  return op == kBarrier || op == kEieio || op == kSync;
}
// Tag-specific barrier: the b modifier, mfcsync and mfceieio.
constexpr bool has_barrier(std::uint16_t op) {
  return ((is_dma(op) || is_sndsig(op)) && (op & 1u) != 0) || op == kEieio || op == kSync;
}
// Waits for earlier commands of its tag: f, b, and putqlluc's implied fence.
constexpr bool has_fence(std::uint16_t op) {
  return ((is_dma(op) || is_sndsig(op)) && (op & 2u) != 0) || has_barrier(op) ||
         op == kPutqlluc;
}

template <class Queue>
bool eligible(const Queue& q, std::size_t i) {
  const MfcEntry& e = q.at(i);
  if (e.stage == MfcStage::StallNotify) return false;
  if (e.stage != MfcStage::Queued) return true;
  const std::uint16_t op = e.cmd.opcode;
  for (std::size_t j = 0; j < i; ++j) {
    const MfcCommand& p = q.at(j).cmd;
    if (p.opcode == kBarrier || op == kBarrier) return false;
    if (p.tag != e.cmd.tag) continue;
    if (has_fence(op)) return false;
    if (has_barrier(p.opcode)) {
      for (std::size_t k = 0; k < j; ++k)
        if (q.at(k).cmd.tag == e.cmd.tag) return false;
    }
  }
  return true;
}

// Size and alignment of one transfer or list element.
bool aligned(std::uint32_t size, std::uint32_t lsa, std::uint64_t ea) {
  if (size > kMaxTransfer) return false;
  if (size == 0) return true;
  if (size == 1 || size == 2 || size == 4 || size == 8)
    return lsa % size == 0 && (lsa & 15u) == (ea & 15u);
  return size % 16 == 0 && (lsa & 15u) == 0 && (ea & 15u) == 0;
}

MfcFault check(const MfcCommand& c, bool proxy) {
  const std::uint16_t op = c.opcode;
  if (!mfc_opcode_valid(op) || c.tag > 31) return MfcFault::InvalidCommand;
  const bool atomic = op == kPutlluc || op == kPutllc || op == kPutqlluc || op == kGetllar;
  if (proxy && (is_list(op) || atomic)) return MfcFault::InvalidCommand;
  if (!proxy && is_start(op)) return MfcFault::InvalidCommand;
  if (atomic || is_sync_only(op)) return MfcFault::None;  // parameters not checked
  if (is_list(op)) {
    if (c.size > kMaxTransfer || c.size % 8 != 0 || c.eal % 8 != 0) return MfcFault::Alignment;
    return MfcFault::None;
  }
  if (is_sndsig(op) && c.size != 4) return MfcFault::Alignment;
  return aligned(c.size, c.lsa, c.eal) ? MfcFault::None : MfcFault::Alignment;
}

struct Mfc {
  System& system;
  unsigned index;
  SPEState& spe;
  Tracer trace;
  MfcLsAccess access{};

  void fault(MfcFault code, const MfcCommand& cmd, bool proxy) {
    MfcState& m = spe.mfc;
    // A proxy fault suspends both queues (CBEA 8.1.5).
    m.queue_suspended = true;
    if (proxy) m.proxy_suspended = true;
    m.fault = code;
    m.fault_id = cmd.id;
    trace(Component::Mfc, EventKind::MfcFaulted,
          {static_cast<std::uint64_t>(code), cmd.opcode, 0, 0}, cmd.id);
  }

  // The Local Store side of a transfer. A proxy command is an outside agent, so
  // it cannot reach an isolated area.
  std::size_t closed(std::uint32_t lsa, std::size_t size, bool proxy) const {
    if (!proxy || spe.isolation == IsolationPhase::Normal) return 0;
    const std::uint32_t a = lsa & spe.ls.lslr();
    const std::uint32_t open = system.config.isolation_open_base;
    return a >= open ? 0 : std::min<std::size_t>(size, open - a);
  }

  bool move(bool get, std::uint64_t ea, std::uint32_t lsa, std::uint32_t size, bool proxy) {
    access = {lsa & spe.ls.lslr(), size, get};
    std::array<std::uint8_t, kLsLineBytes> buffer{};
    const std::span<std::uint8_t> data(buffer.data(), size);
    const std::size_t skip = closed(lsa, size, proxy);
    if (skip != 0)
      trace(Component::Iso, EventKind::IsoBlocked, {lsa, skip, get ? 1u : 0u, 0});
    if (get) {
      if (!storage_read(system, index, ea, data)) return false;
      spe.ls.write_bytes(lsa + static_cast<std::uint32_t>(skip), data.subspan(skip));
      return true;
    }
    spe.ls.read_bytes(lsa + static_cast<std::uint32_t>(skip), data.subspan(skip));
    return storage_write(system, index, ea, data);
  }

  void atomic() {
    const MfcCommand cmd = spe.mfc.atomic.at(0);
    if (!mfc_opcode_valid(cmd.opcode) || cmd.tag > 31) {
      fault(MfcFault::InvalidCommand, cmd, false);
      return;
    }
    // assumed: the low 7 bits of both addresses are ignored.
    const std::uint64_t ea =
        ((std::uint64_t{cmd.eah} << 32) | cmd.eal) & ~std::uint64_t{kLsLineBytes - 1};
    const std::uint32_t lsa = cmd.lsa & ~(kLsLineBytes - 1);
    Reservation& r = spe.reservation;
    std::array<std::uint8_t, kLsLineBytes> line{};
    std::uint32_t status = 0;
    if (cmd.opcode == kGetllar) {
      if (!storage_read(system, index, ea, line)) return fault(MfcFault::Storage, cmd, false);
      if (r.valid && r.ea != ea) trace(Component::Mfc, EventKind::ReservationLost, {r.ea, 0, 0, 0});
      spe.ls.write_bytes(lsa, line);
      access = {lsa & spe.ls.lslr(), kLsLineBytes, true};
      r = {true, ea, line};
      trace(Component::Mfc, EventKind::ReservationSet, {ea, 0, 0, 0});
      status = 4;  // G
    } else {
      const bool conditional = cmd.opcode == kPutllc;
      const bool store = !conditional || (r.valid && r.ea == ea);
      status = conditional ? (store ? 0u : 1u) : 2u;  // S, or U
      // The command consumes the reservation, whether or not it stores.
      if (r.valid) trace(Component::Mfc, EventKind::ReservationLost, {r.ea, 0, 0, 0});
      r = {};
      if (store) {
        spe.ls.read_bytes(lsa, line);
        access = {lsa & spe.ls.lslr(), kLsLineBytes, false};
        if (!storage_write(system, index, ea, line)) return fault(MfcFault::Storage, cmd, false);
      }
    }
    detail::trace_dma(trace, DmaPhase::Complete, cmd, ea, lsa, kLsLineBytes, false);
    spe.mfc.atomic = {};
    spe.mfc.atomic_status = {{status}, 1};
    queue_freed(detail::mfc_queue_free(spe.mfc) == 1);
  }

  void queue_freed(bool was_full) {
    if (was_full) detail::raise_events(spe, event::kQv, trace);
  }

  template <class Queue>
  void complete(Queue& q, std::size_t i, bool proxy) {
    const MfcEntry e = q.at(i);
    const bool was_full = !proxy && detail::mfc_queue_free(spe.mfc) == 0;
    detail::trace_dma(trace, DmaPhase::Complete, e.cmd, e.ea, e.lsa, e.size, proxy);
    q.erase(i);
    queue_freed(was_full);
    detail::mfc_check_queries(spe, trace);
    // The s modifier starts the SPU once the data is in place.
    if (is_start(e.cmd.opcode) && (spe.status & status::kRunning) == 0 &&
        spe.isolation == IsolationPhase::Normal) {
      const std::uint32_t old = spe.status;
      spe.status = status::kRunning;
      trace(Component::Mfc, EventKind::StatusChange, {old, spe.status, 0, 0});
    }
  }

  template <class Queue>
  void advance(Queue& q, std::size_t i, bool proxy) {
    MfcEntry& e = q.at(i);
    const MfcCommand& c = e.cmd;
    const std::uint16_t op = c.opcode;
    switch (e.stage) {
      case MfcStage::Queued: {
        const MfcFault f = check(c, proxy);
        if (f != MfcFault::None) return fault(f, c, proxy);
        detail::trace_dma(trace, DmaPhase::Start, c, (std::uint64_t{c.eah} << 32) | c.eal, c.lsa,
                          c.size, proxy);
        if (is_sync_only(op)) return complete(q, i, proxy);
        e.ea = (std::uint64_t{c.eah} << 32) | c.eal;
        e.lsa = c.lsa;
        e.size = c.size;
        if (is_list(op)) {
          e.list_addr = c.eal;
          e.list_left = c.size;
          e.size = 0;
          e.stage = MfcStage::ListFetch;
        } else if (op == kPutqlluc) {
          e.ea &= ~std::uint64_t{kLsLineBytes - 1};
          e.lsa &= ~(kLsLineBytes - 1);
          e.size = kLsLineBytes;
          e.stage = MfcStage::Transfer;
        } else if (c.size == 0) {
          return complete(q, i, proxy);
        } else {
          e.stage = MfcStage::Transfer;
        }
        return;
      }
      case MfcStage::ListFetch: {
        if (e.list_left == 0) return complete(q, i, proxy);
        std::array<std::uint8_t, 8> raw{};
        spe.ls.read_bytes(e.list_addr, raw);
        access = {e.list_addr & spe.ls.lslr(), 8, false};
        std::uint32_t head = 0, leal = 0;
        for (unsigned k = 0; k < 4; ++k) head = (head << 8) | raw[k];
        for (unsigned k = 4; k < 8; ++k) leal = (leal << 8) | raw[k];
        const std::uint32_t size = head & 0x7FFFu;
        // Every element shares the command's EAH.
        const std::uint64_t ea = (std::uint64_t{c.eah} << 32) | leal;
        // A short element takes the effective address's place in the quadword.
        const std::uint32_t lsa =
            size != 0 && size < 16 ? (e.lsa & ~15u) | (leal & 15u) : e.lsa;
        if ((head & 0x7FFF8000u) != 0 || !aligned(size, lsa, ea))
          return fault(MfcFault::Alignment, c, proxy);
        e.ea = ea;
        e.lsa = lsa;
        e.size = size;
        e.done = 0;
        e.stall_after = (head >> 31) != 0;
        e.list_addr += 8;
        e.list_left -= 8;
        detail::trace_dma(trace, DmaPhase::ListElement, c, ea, lsa, size, proxy);
        e.stage = MfcStage::Transfer;
        if (size == 0) element_done(q, i, proxy);
        return;
      }
      case MfcStage::Transfer: {
        const std::uint64_t ea = e.ea + e.done;
        const std::uint32_t lsa = e.lsa + e.done;
        const std::uint32_t n = std::min<std::uint32_t>(
            e.size - e.done, kLsLineBytes - static_cast<std::uint32_t>(ea % kLsLineBytes));
        detail::trace_dma(trace, DmaPhase::Packet, c, ea, lsa, n, proxy);
        if (!move(is_get(op), ea, lsa, n, proxy)) return fault(MfcFault::Storage, c, proxy);
        if (op == kPutqlluc && spe.reservation.valid) {  // as putlluc
          trace(Component::Mfc, EventKind::ReservationLost, {spe.reservation.ea, 0, 0, 0});
          spe.reservation = {};
        }
        e.done += n;
        if (e.done < e.size) return;
        if (is_list(op)) return element_done(q, i, proxy);
        return complete(q, i, proxy);
      }
      case MfcStage::StallNotify: return;
    }
  }

  template <class Queue>
  void element_done(Queue& q, std::size_t i, bool proxy) {
    MfcEntry& e = q.at(i);
    e.lsa = (e.lsa + e.size + 15u) & ~15u;  // next element starts on a quadword
    e.done = 0;
    if (e.list_left == 0) return complete(q, i, proxy);  // S on the last element is ignored
    if (!e.stall_after) {
      e.stage = MfcStage::ListFetch;
      return;
    }
    e.stage = MfcStage::StallNotify;
    detail::trace_dma(trace, DmaPhase::Stall, e.cmd, e.ea, e.lsa, e.size, proxy);
    const bool was_empty = spe.mfc.list_stall_status.empty();
    spe.mfc.list_stall_status.data[0] |= 1u << e.cmd.tag;
    spe.mfc.list_stall_status.count = 1;
    if (was_empty) detail::raise_events(spe, event::kSn, trace);
  }

  void step() {
    MfcState& m = spe.mfc;
    if (m.ms_sync_mmio_pending) m.ms_sync_mmio_pending = false;
    // assumed: transfers arrive whole within a step, so a sync request is
    // satisfied at the next one.
    if (m.ms_sync_pending) {
      m.ms_sync_pending = false;
      detail::raise_events(spe, event::kMs, trace);
    }
    if (!m.queue_suspended && !m.atomic.empty()) return atomic();

    // The oldest eligible command after the last one served, else the oldest.
    std::uint64_t next = 0, oldest = 0;
    std::size_t next_at = 0, oldest_at = 0;
    bool next_proxy = false, oldest_proxy = false;
    const auto scan = [&](const auto& q, bool proxy) {
      for (std::size_t i = 0; i < q.size(); ++i) {
        if (!eligible(q, i)) continue;
        const std::uint64_t id = q.at(i).cmd.id;
        if (oldest == 0 || id < oldest) oldest = id, oldest_at = i, oldest_proxy = proxy;
        if (id > m.last_served && (next == 0 || id < next))
          next = id, next_at = i, next_proxy = proxy;
      }
    };
    if (!m.queue_suspended) scan(m.queue, false);
    if (!m.proxy_suspended) scan(m.proxy_queue, true);
    if (oldest == 0) return;
    if (next == 0) next = oldest, next_at = oldest_at, next_proxy = oldest_proxy;
    m.last_served = next;
    if (next_proxy)
      advance(m.proxy_queue, next_at, true);
    else
      advance(m.queue, next_at, false);
  }
};

}  // namespace

bool mfc_opcode_valid(std::uint32_t opcode) {
  switch (opcode) {
    case 0x20: case 0x21: case 0x22: case 0x24: case 0x25: case 0x26: case 0x28: case 0x29:
    case 0x2A: case 0x30: case 0x31: case 0x32: case 0x34: case 0x35: case 0x36: case 0x40:
    case 0x41: case 0x42: case 0x44: case 0x45: case 0x46: case 0x48: case 0x49: case 0x4A:
    case 0xA0: case 0xA1: case 0xA2: case 0xB0: case 0xB4: case 0xB8: case 0xC0: case 0xC8:
    case 0xCC: case 0xD0:
      return true;
    default:
      return false;
  }
}

MfcLsAccess mfc_step(System& system, unsigned index) {
  Mfc mfc{system, index, system.spes[index], {system.events, static_cast<std::uint8_t>(index)}};
  mfc.step();
  return mfc.access;
}

}  // namespace spu
