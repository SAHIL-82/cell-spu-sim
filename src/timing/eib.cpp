// The EIB: command bus, four data rings, element ramps, and the DMA side of the
// Local Stores (spec: project specification "Element Interconnect Bus"; ref:
// eib_ring.tsv). mic.cpp holds the memory controller.
//
// assumed: one command bus grant per EIB cycle, which is what caps the bus at
// 204.8 GB/s; round-robin among requesters. Data arbitration serves the MIC
// first, then the longest waiting. A transfer holds its path's segments until
// its last beat arrives.
#include <algorithm>

#include "interconnect.hpp"

namespace spu {
namespace {

using detail::Bus;

constexpr unsigned kPpeRequester = 8;
constexpr std::size_t kMaxPackets = 9 * (timing::kMaxOutstanding + 1);

unsigned requester_of(const BusRequest& r) {
  return r.spe == kMachineWide ? kPpeRequester : r.spe;
}

struct Path {
  unsigned hops;
  std::uint16_t segments;  // bit k: the link between positions k and k + 1
};

Path path(unsigned source, unsigned destination, bool clockwise) {
  const unsigned n = timing::kElements;
  Path p{clockwise ? (destination + n - source) % n : (source + n - destination) % n, 0};
  for (unsigned k = 0; k < p.hops; ++k) {
    const unsigned link = clockwise ? (source + k) % n : (source + n - 1 - k) % n;
    p.segments = static_cast<std::uint16_t>(p.segments | (1u << link));
  }
  return p;
}

bool clockwise_ring(unsigned ring) { return ring < timing::kRings / 2; }

// The Local Store the data is read from when it gets on a ring, or -1.
int ls_source(const Packet& p) {
  switch (p.request.op) {
    case BusOp::Put: return p.request.spe;
    case BusOp::Get:
    case BusOp::Getllar:
    case BusOp::PpeRead: return p.region == StorageRegion::Ls ? p.target_spe : -1;
    default: return -1;  // atomic and PPE writes carry their data
  }
}

// The Local Store the data is written to on arrival, or -1.
int ls_destination(const Packet& p) {
  switch (p.request.op) {
    case BusOp::Get:
    case BusOp::Getllar: return p.request.spe;
    case BusOp::Put:
    case BusOp::PpeWrite:
    case BusOp::Putllc:
    case BusOp::Putlluc: return p.region == StorageRegion::Ls ? p.target_spe : -1;
    default: return -1;
  }
}

void ring_arbitrate(Bus& bus) {
  InterconnectState& s = bus.state;
  const std::uint64_t now = bus.context.cycle / timing::kEibPeriod;
  std::array<std::uint16_t, kMaxPackets> waiting{};
  std::size_t count = 0;
  for (std::size_t i = 0; i < s.packets.size(); ++i)
    if (s.packets[i].stage == PacketStage::RingWait)
      waiting[count++] = static_cast<std::uint16_t>(i);
  std::sort(waiting.begin(), waiting.begin() + static_cast<std::ptrdiff_t>(count),
            [&](std::uint16_t a, std::uint16_t b) {
              const Packet &x = s.packets[a], &y = s.packets[b];
              const bool xm = x.source != timing::kMicElement;
              const bool ym = y.source != timing::kMicElement;
              if (xm != ym) return ym;
              if (x.since != y.since) return x.since < y.since;
              return x.id < y.id;
            });

  for (std::size_t k = 0; k < count; ++k) {
    Packet& p = s.packets[waiting[k]];
    const auto deny = [&](EibBlock why) {
      bus.emit(p, EventKind::EibDeny,
               {static_cast<std::uint64_t>(why), p.source, p.destination, 0});
    };
    const unsigned cw = path(p.source, p.destination, true).hops;
    const unsigned hops = std::min(cw, (timing::kElements - cw) % timing::kElements);
    if (s.on_ramp_free[p.source] > now) {
      deny(EibBlock::OnRamp);
      continue;
    }
    if (s.off_ramp_free[p.destination] > now + hops) {
      deny(EibBlock::OffRamp);
      continue;
    }
    int chosen = -1;
    for (unsigned ring = 0; ring < timing::kRings && chosen < 0; ++ring) {
      const Path candidate = path(p.source, p.destination, clockwise_ring(ring));
      if (candidate.hops != hops || s.ring_free[ring] > now) continue;
      unsigned flows = 0;
      std::uint16_t used = 0;
      for (const Packet& other : s.packets) {
        if (other.stage != PacketStage::Ring || other.ring != ring) continue;
        ++flows;
        used = static_cast<std::uint16_t>(
            used | path(other.source, other.destination, clockwise_ring(ring)).segments);
      }
      if (flows < timing::kFlowsPerRing && (used & candidate.segments) == 0)
        chosen = static_cast<int>(ring);
    }
    if (chosen < 0) {
      deny(EibBlock::RingBusy);
      continue;
    }
    p.ring = static_cast<std::uint8_t>(chosen);
    p.hops = static_cast<std::uint8_t>(hops);
    p.stage = PacketStage::Ring;
    p.age = 0;
    s.ring_free[p.ring] = now + timing::kRingInterval;
    s.on_ramp_free[p.source] = now + timing::kPacketBeats;
    s.off_ramp_free[p.destination] = now + hops + timing::kPacketBeats;
    bus.emit(p, EventKind::EibGrant,
             {p.ring, p.source | (std::uint64_t{p.destination} << 8), hops, p.request.bytes});
  }
}

void command_arbitrate(Bus& bus) {
  InterconnectState& s = bus.state;
  for (unsigned k = 1; k <= kPpeRequester + 1; ++k) {
    const unsigned who = (s.command_last + k) % (kPpeRequester + 1);
    for (Packet& p : s.packets) {
      if (p.stage != PacketStage::CommandWait || requester_of(p.request) != who) continue;
      p.stage = PacketStage::Command;
      p.age = 0;
      s.command_last = static_cast<std::uint8_t>(who);
      bus.emit(p, EventKind::EibCommand,
               {static_cast<std::uint64_t>(p.request.op), p.request.ea, p.request.bytes, 0});
      for (const Packet& loser : s.packets)
        if (loser.stage == PacketStage::CommandWait)
          bus.emit(loser, EventKind::EibDeny,
                   {static_cast<std::uint64_t>(EibBlock::CommandBus), loser.source,
                    loser.destination, 0});
      return;
    }
  }
}

// The data is where it was going: apply it and tell the requester.
void deliver(Bus& bus, Packet& p) {
  const BusRequest& r = p.request;
  p.stage = PacketStage::Done;
  bus.emit(p, EventKind::EibDelivered,
           {static_cast<std::uint64_t>(r.op), r.ea, r.lsa, r.bytes});
  switch (r.op) {
    case BusOp::Put:
    case BusOp::Get:
      mfc_write_destination(bus.system, r, p.data);
      mfc_request_done(bus.system, r);
      break;
    case BusOp::Getllar:
    case BusOp::Putllc:
    case BusOp::Putlluc: mfc_atomic_finish(bus.system, r, p.status, p.data); break;
    case BusOp::PpeWrite:
      storage_write(bus.system, kMachineWide, r.ea, {p.data.data(), r.bytes});
      --bus.state.ppe_outstanding;
      break;
    case BusOp::PpeRead: --bus.state.ppe_outstanding; break;
    case BusOp::None: break;
  }
}

// An address in an aliased Local Store, as an offset into it.
std::uint32_t alias_offset(const Bus& bus, std::uint64_t ea) {
  return static_cast<std::uint32_t>((ea - bus.system.config.spe_base) % kSpeStride);
}

// Writes one delivered packet into SPE `spe`'s Local Store, if it is due.
void ls_write(Bus& bus, unsigned spe) {
  if (bus.state.ls_write_free[spe] > bus.context.cycle) return;
  Packet* first = nullptr;
  for (Packet& p : bus.state.packets)
    if (p.stage == PacketStage::LsWait && ls_destination(p) == static_cast<int>(spe) &&
        (first == nullptr || p.order < first->order))
      first = &p;
  if (first == nullptr) return;
  const BusOp op = first->request.op;
  const std::uint32_t lsa = op == BusOp::Get || op == BusOp::Getllar
                                ? first->request.lsa
                                : alias_offset(bus, first->request.ea);
  bus.state.ls_write_free[spe] = bus.context.cycle + timing::kRampLsSpacing;
  bus.claim_ls(spe, lsa, first->request.bytes, true);
  deliver(bus, *first);
}

// Reads the oldest outbound data of SPE `spe` into a send buffer. True if a
// read is still wanted and there is a buffer for it.
bool ls_read(Bus& bus, unsigned spe) {
  Packet* first = nullptr;
  unsigned buffered = 0;
  for (Packet& p : bus.state.packets) {
    if (ls_source(p) != static_cast<int>(spe)) continue;
    buffered += p.stage == PacketStage::RingWait;
    if (p.stage == PacketStage::LsRead && (first == nullptr || p.order < first->order))
      first = &p;
  }
  if (first == nullptr) return false;
  Packet& p = *first;
  if (!bus.ls_free(spe) || bus.state.ls_read_free[spe] > bus.context.cycle ||
      buffered >= timing::kSendBuffers) {
    bus.emit(p, EventKind::EibDeny,
             {static_cast<std::uint64_t>(EibBlock::LsPort), p.source, p.destination, 0});
    return buffered < timing::kSendBuffers;
  }
  const BusOp op = p.request.op;
  if (op == BusOp::Put || op == BusOp::Get) mfc_read_source(bus.system, p.request, p.data);
  bus.state.ls_read_free[spe] = bus.context.cycle + timing::kRampLsSpacing;
  bus.claim_ls(spe, op == BusOp::Put ? p.request.lsa : alias_offset(bus, p.request.ea),
               p.request.bytes, false);
  p.stage = PacketStage::RingWait;
  p.since = bus.context.cycle;
  return false;
}

// The DMA side of each Local Store: at most one access. Reads keep the send
// ramp fed on its 16-cycle cadence; an arrived packet waits in its buffer for a
// slot that does not delay the next read (assumed policy). Without this the two
// directions fall out of step and the ramps lose bandwidth.
void ls_ports(Bus& bus) {
  for (unsigned spe = 0; spe < bus.system.spes.size(); ++spe) {
    const bool read_wanted = ls_read(bus, spe);
    const std::uint64_t clear = bus.context.cycle + timing::kDmaLsSpacing;
    if (bus.ls_free(spe) && !(read_wanted && clear > bus.state.ls_read_free[spe]))
      ls_write(bus, spe);
  }
  for (const Packet& p : bus.state.packets)
    if (p.stage == PacketStage::LsWait)
      bus.emit(p, EventKind::EibDeny,
               {static_cast<std::uint64_t>(EibBlock::LsDeliver), p.source, p.destination, 0});
}

// The end of the command and snoop phases: where the data goes next.
void command_done(Bus& bus, Packet& p) {
  const BusOp op = p.request.op;
  if (op == BusOp::Getllar || op == BusOp::Putllc || op == BusOp::Putlluc) {
    p.status = mfc_atomic_commit(bus.system, p.request, p.data);
    if (p.status == 1) return deliver(bus, p);  // putllc failed: no data moves
  }
  const bool read = op == BusOp::Get || op == BusOp::Getllar || op == BusOp::PpeRead;
  if (read && p.region == StorageRegion::Ram) return bus.enter_mic(p);
  p.stage = ls_source(p) >= 0 ? PacketStage::LsRead : PacketStage::RingWait;
  p.since = bus.context.cycle;
  p.order = bus.state.next_order++;
}

void arrived(Bus& bus, Packet& p) {
  const bool write = p.destination == timing::kMicElement && p.region == StorageRegion::Ram;
  if (write) return bus.enter_mic(p);
  if (ls_destination(p) >= 0) {
    p.stage = PacketStage::LsWait;
    p.order = bus.state.next_order++;
    return;
  }
  deliver(bus, p);
}

void advance(Bus& bus) {
  for (Packet& p : bus.state.packets) {
    switch (p.stage) {
      case PacketStage::Command:
        if (++p.age == timing::kCommandStages) command_done(bus, p);
        break;
      case PacketStage::Ring: {
        ++p.age;
        if (p.age % timing::kEibPeriod == 0 && p.age / timing::kEibPeriod <= p.hops) {
          const unsigned done = p.age / timing::kEibPeriod;
          const unsigned at = clockwise_ring(p.ring)
                                  ? (p.source + done) % timing::kElements
                                  : (p.source + timing::kElements - done) % timing::kElements;
          bus.emit(p, EventKind::EibHop, {p.ring, at, done, p.hops});
        }
        if (p.age == timing::kEibPeriod * (timing::kPacketBeats + p.hops)) arrived(bus, p);
        break;
      }
      case PacketStage::Dram: bus.advance_dram(p); break;
      default: break;
    }
  }
}

}  // namespace

namespace detail {

void Bus::claim_ls(unsigned spe, std::uint32_t lsa, std::uint32_t bytes, bool write) {
  state.ls_dma_free[spe] = context.cycle + timing::kDmaLsSpacing;
  ls[spe] = {lsa & system.spes[spe].ls.lslr(), bytes, write};
}

void Bus::complete(Packet& p) { deliver(*this, p); }

}  // namespace detail

void interconnect_cycle(InterconnectState& state, System& system,
                        const InterconnectContext& context,
                        std::array<MfcLsAccess, kMaxSpes>& ls) {
  Bus bus{state, system, context, ls};
  // A purged or reset MFC's packets are dead.
  std::erase_if(state.packets, [&](const Packet& p) {
    return p.request.spe != kMachineWide &&
           p.request.epoch != system.spes[p.request.spe].mfc_epoch;
  });
  advance(bus);
  ls_ports(bus);
  bus.mic_arbitrate();
  if (context.cycle % timing::kEibPeriod == 0) {
    ring_arbitrate(bus);
    command_arbitrate(bus);
  }
  std::erase_if(state.packets, [](const Packet& p) { return p.stage == PacketStage::Done; });
}

MfcPorts interconnect_ports(InterconnectState& state, const SPEState& spe, unsigned index,
                            std::uint64_t cycle) {
  MfcPorts ports;
  ports.max_outstanding = timing::kMaxOutstanding;
  ports.ls_ready = state.ls_dma_free[index] <= cycle;
  std::uint64_t& mark = state.sync_mark[index];
  if (!spe.mfc.ms_sync_pending && !spe.mfc.ms_sync_mmio_pending) {
    mark = 0;
    return ports;
  }
  // assumed: a multisource sync waits for the transfers into this SPE that were
  // already on the bus when the MFC first saw the request.
  if (mark == 0) mark = state.next_id;
  for (const Packet& p : state.packets)
    if (p.id < mark && ls_destination(p) == static_cast<int>(index)) ports.inbound_idle = false;
  if (ports.inbound_idle) mark = 0;
  return ports;
}

void interconnect_send(InterconnectState& state, const System& system, const BusRequest& request,
                       const LineData& data) {
  if (state.packets.capacity() < kMaxPackets) state.packets.reserve(kMaxPackets);
  const StorageTarget target = storage_locate(system, request.ea, request.bytes);
  Packet p;
  p.id = state.next_id++;
  p.request = request;
  p.region = target.region;
  p.target_spe = static_cast<std::uint8_t>(target.spe);
  p.data = data;
  const std::uint8_t own = request.spe == kMachineWide ? timing::kPpeElement
                                                       : timing::kSpeElement[request.spe];
  const std::uint8_t other = target.region == StorageRegion::Ram
                                 ? timing::kMicElement
                                 : timing::kSpeElement[target.spe];
  const bool read = request.op == BusOp::Get || request.op == BusOp::Getllar ||
                    request.op == BusOp::PpeRead;
  p.source = read ? other : own;
  p.destination = read ? own : other;
  state.packets.push_back(p);
}

}  // namespace spu
