// The MFC state machine: command checks, ordering, transfers, lists and atomic
// lock-line commands (spec: CBEA v1.02 chapter 7; ref: mfc_commands.tsv).
//
// Data does not move here: the MFC unrolls commands into bus requests, and the
// interconnect (spu_timing) calls back when each one's data is read, written
// and delivered.
//
// assumed: one action per MFC per step; eligible commands are served in
// round-robin order of enqueue; a request never crosses a 128-byte boundary of
// the effective address.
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
bool eligible(const Queue& q, std::size_t i, bool ls_ready, bool can_send) {
  const MfcEntry& e = q.at(i);
  if (e.stage == MfcStage::StallNotify || e.stage == MfcStage::Drain) return false;
  if (e.stage == MfcStage::ListFetch) return ls_ready || e.list_left == 0;
  if (e.stage == MfcStage::Transfer) return can_send;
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
  MfcStepResult out{};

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

  BusRequest request(BusOp op, const MfcCommand& c, std::uint64_t ea, std::uint32_t lsa,
                     std::uint32_t bytes, bool proxy) const {
    return {op,   static_cast<std::uint8_t>(index), proxy, c.opcode, c.id, spe.mfc_epoch,
            ea,   lsa,                              bytes};
  }

  // Sends an immediate atomic command. False if it must wait for the LS port.
  bool atomic(const MfcPorts& ports) {
    const MfcCommand cmd = spe.mfc.atomic.at(0);
    if (!mfc_opcode_valid(cmd.opcode) || cmd.tag > 31) {
      fault(MfcFault::InvalidCommand, cmd, false);
      return true;
    }
    const bool put = cmd.opcode != kGetllar;
    if (put && !ports.ls_ready) return false;
    // assumed: the low 7 bits of both addresses are ignored.
    const std::uint64_t ea =
        ((std::uint64_t{cmd.eah} << 32) | cmd.eal) & ~std::uint64_t{kLsLineBytes - 1};
    const std::uint32_t lsa = cmd.lsa & ~(kLsLineBytes - 1);
    const StorageRegion region = storage_locate(system, ea, kLsLineBytes).region;
    if (region != StorageRegion::Ram && region != StorageRegion::Ls) {
      fault(MfcFault::Storage, cmd, false);
      return true;
    }
    const BusOp op = !put                  ? BusOp::Getllar
                     : cmd.opcode == kPutllc ? BusOp::Putllc
                                             : BusOp::Putlluc;
    out.request = request(op, cmd, ea, lsa, kLsLineBytes, false);
    if (put) {
      spe.ls.read_bytes(lsa, out.data);
      out.ls = {lsa & spe.ls.lslr(), kLsLineBytes, false};
    }
    spe.mfc.atomic_issued = true;
    detail::trace_dma(trace, DmaPhase::Packet, cmd, ea, lsa, kLsLineBytes, false);
    return true;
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
        if (e.list_left == 0) return settle(q, i, proxy);
        std::array<std::uint8_t, 8> raw{};
        spe.ls.read_bytes(e.list_addr, raw);
        out.ls = {e.list_addr & spe.ls.lslr(), 8, false};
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
        if (size == 0) element_unrolled(q, i, proxy);
        return;
      }
      case MfcStage::Transfer: {
        const std::uint64_t ea = e.ea + e.done;
        const std::uint32_t lsa = e.lsa + e.done;
        const std::uint32_t n = std::min<std::uint32_t>(
            e.size - e.done, kLsLineBytes - static_cast<std::uint32_t>(ea % kLsLineBytes));
        if (storage_locate(system, ea, n).region == StorageRegion::None)
          return fault(MfcFault::Storage, c, proxy);
        detail::trace_dma(trace, DmaPhase::Packet, c, ea, lsa, n, proxy);
        out.request = request(is_get(op) ? BusOp::Get : BusOp::Put, c, ea, lsa, n, proxy);
        e.done += n;
        ++e.in_flight;
        ++spe.mfc.outstanding;
        if (e.done == e.size) element_unrolled(q, i, proxy);
        return;
      }
      case MfcStage::Drain:
      case MfcStage::StallNotify: return;
    }
  }

  // The current transfer or element has been sent in full. The next element may
  // be fetched while its data is still moving, unless it asks for a stall.
  template <class Queue>
  void element_unrolled(Queue& q, std::size_t i, bool proxy) {
    MfcEntry& e = q.at(i);
    if (is_list(e.cmd.opcode) && e.list_left != 0 && !e.stall_after) return next_element(e);
    e.stage = MfcStage::Drain;
    settle(q, i, proxy);
  }

  void next_element(MfcEntry& e) {
    e.lsa = (e.lsa + e.size + 15u) & ~15u;  // next element starts on a quadword
    e.done = 0;
    e.stage = MfcStage::ListFetch;
  }

  // Completes a command, or raises its list stall, once nothing is in flight.
  template <class Queue>
  void settle(Queue& q, std::size_t i, bool proxy) {
    MfcEntry& e = q.at(i);
    if (e.in_flight != 0) {
      e.stage = MfcStage::Drain;
      return;
    }
    // The S flag on the last element is ignored.
    if (!is_list(e.cmd.opcode) || e.list_left == 0) return complete(q, i, proxy);
    next_element(e);
    e.stage = MfcStage::StallNotify;
    detail::trace_dma(trace, DmaPhase::Stall, e.cmd, e.ea, e.lsa, e.size, proxy);
    const bool was_empty = spe.mfc.list_stall_status.empty();
    spe.mfc.list_stall_status.data[0] |= 1u << e.cmd.tag;
    spe.mfc.list_stall_status.count = 1;
    if (was_empty) detail::raise_events(spe, event::kSn, trace);
  }

  template <class Queue>
  void delivered(Queue& q, const BusRequest& r) {
    for (std::size_t i = 0; i < q.size(); ++i) {
      MfcEntry& e = q.at(i);
      if (e.cmd.id != r.command) continue;
      --e.in_flight;
      if (e.stage == MfcStage::Drain && e.in_flight == 0) settle(q, i, r.proxy);
      return;
    }
  }

  void step(const MfcPorts& ports) {
    MfcState& m = spe.mfc;
    if (ports.inbound_idle) {
      m.ms_sync_mmio_pending = false;
      if (m.ms_sync_pending) {
        m.ms_sync_pending = false;
        detail::raise_events(spe, event::kMs, trace);
      }
    }
    if (!m.queue_suspended && !m.atomic.empty() && !m.atomic_issued && atomic(ports)) return;

    // The oldest eligible command after the last one served, else the oldest.
    const bool can_send = m.outstanding < ports.max_outstanding;
    std::uint64_t next = 0, oldest = 0;
    std::size_t next_at = 0, oldest_at = 0;
    bool next_proxy = false, oldest_proxy = false;
    const auto scan = [&](const auto& q, bool proxy) {
      for (std::size_t i = 0; i < q.size(); ++i) {
        if (!eligible(q, i, ports.ls_ready, can_send)) continue;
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

Mfc make_mfc(System& system, unsigned index) {
  return {system, index, system.spes[index],
          {system.events, static_cast<std::uint8_t>(index)}};
}

// Bytes at the start of a proxy command's Local Store side that lie in an
// isolated area: a proxy command is an outside agent.
std::size_t closed(const System& system, const BusRequest& r) {
  const SPEState& spe = system.spes[r.spe];
  if (!r.proxy || spe.isolation == IsolationPhase::Normal) return 0;
  const std::uint32_t a = r.lsa & spe.ls.lslr();
  const std::uint32_t open = system.config.isolation_open_base;
  return a >= open ? 0 : std::min<std::size_t>(r.bytes, open - a);
}

void trace_closed(System& system, const BusRequest& r, std::size_t skip, bool get) {
  if (skip != 0)
    detail::Tracer{system.events, r.spe}(Component::Iso, EventKind::IsoBlocked,
                                         {r.lsa, skip, get ? 1u : 0u, 0});
}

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

MfcStepResult mfc_step(System& system, unsigned index, const MfcPorts& ports) {
  Mfc mfc = make_mfc(system, index);
  mfc.step(ports);
  return mfc.out;
}

void mfc_read_source(System& system, const BusRequest& r, LineData& data) {
  const std::span<std::uint8_t> out(data.data(), r.bytes);
  if (r.op == BusOp::Get) {
    storage_read(system, r.spe, r.ea, out);  // mapped: checked when sent
    return;
  }
  const std::size_t skip = closed(system, r);
  trace_closed(system, r, skip, false);
  system.spes[r.spe].ls.read_bytes(r.lsa + static_cast<std::uint32_t>(skip), out.subspan(skip));
}

void mfc_write_destination(System& system, const BusRequest& r, const LineData& data) {
  const std::span<const std::uint8_t> in(data.data(), r.bytes);
  SPEState& spe = system.spes[r.spe];
  if (r.op == BusOp::Get) {
    const std::size_t skip = closed(system, r);
    trace_closed(system, r, skip, true);
    spe.ls.write_bytes(r.lsa + static_cast<std::uint32_t>(skip), in.subspan(skip));
    return;
  }
  storage_write(system, r.spe, r.ea, in);
  if (r.opcode == kPutqlluc && spe.reservation.valid) {  // as putlluc
    detail::Tracer{system.events, r.spe}(Component::Mfc, EventKind::ReservationLost,
                                         {spe.reservation.ea, 0, 0, 0});
    spe.reservation = {};
  }
}

void mfc_request_done(System& system, const BusRequest& r) {
  Mfc mfc = make_mfc(system, r.spe);
  MfcState& m = mfc.spe.mfc;
  --m.outstanding;
  if (r.proxy)
    mfc.delivered(m.proxy_queue, r);
  else
    mfc.delivered(m.queue, r);
}

std::uint32_t mfc_atomic_commit(System& system, const BusRequest& r, LineData& data) {
  SPEState& spe = system.spes[r.spe];
  const detail::Tracer trace{system.events, r.spe};
  Reservation& res = spe.reservation;
  if (r.op == BusOp::Getllar) {
    storage_read(system, r.spe, r.ea, data);
    if (res.valid && res.ea != r.ea)
      trace(Component::Mfc, EventKind::ReservationLost, {res.ea, 0, 0, 0});
    res = {true, r.ea, data};
    trace(Component::Mfc, EventKind::ReservationSet, {r.ea, 0, 0, 0});
    return 4;  // G
  }
  const bool conditional = r.op == BusOp::Putllc;
  const bool store = !conditional || (res.valid && res.ea == r.ea);
  // The command consumes the reservation, whether or not it stores.
  if (res.valid) trace(Component::Mfc, EventKind::ReservationLost, {res.ea, 0, 0, 0});
  res = {};
  if (store) storage_write(system, r.spe, r.ea, data);
  return conditional ? (store ? 0u : 1u) : 2u;  // S, or U
}

void mfc_atomic_finish(System& system, const BusRequest& r, std::uint32_t status,
                       const LineData& data) {
  Mfc mfc = make_mfc(system, r.spe);
  MfcState& m = mfc.spe.mfc;
  if (r.op == BusOp::Getllar) mfc.spe.ls.write_bytes(r.lsa, data);
  detail::trace_dma(mfc.trace, DmaPhase::Complete, m.atomic.at(0), r.ea, r.lsa, r.bytes, false);
  m.atomic = {};
  m.atomic_issued = false;
  m.atomic_status = {{status}, 1};
  mfc.queue_freed(detail::mfc_queue_free(m) == 1);
}

}  // namespace spu
