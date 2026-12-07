#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "spu/observer.hpp"
#include "spu/system.hpp"
#include "spu/types.hpp"

// Layer 2: the Element Interconnect Bus and the Memory Interface Controller.
// Every request is a Packet that occupies one stage and moves only when the
// clock steps. All state is plain data so that CycleSnapshot can copy it. Data
// and reservation semantics are spu_core's (system.hpp).
namespace spu {

namespace timing {
// spec: the ring clock is half the SPU clock. Everything below named "EIB
// cycles" counts that clock; everything else counts SPU cycles.
inline constexpr unsigned kEibPeriod = 2;
inline constexpr unsigned kElements = 12;
inline constexpr unsigned kRings = 4;  // spec: 0 and 1 clockwise, 2 and 3 counterclockwise
inline constexpr unsigned kFlowsPerRing = 3;   // spec
inline constexpr unsigned kRingInterval = 3;   // spec: EIB cycles between starts
inline constexpr unsigned kPacketBeats = 8;    // spec: 8 x 16 bytes, also for short data
// ref (eib_ring.tsv): ring positions. assumed: clockwise is ascending position.
inline constexpr std::array<std::uint8_t, 8> kSpeElement{4, 7, 3, 8, 2, 9, 1, 10};
inline constexpr std::uint8_t kMicElement = 5;
inline constexpr std::uint8_t kPpeElement = 6;
// assumed: command and snoop phases, as one fixed delay after the command bus
// grant. Chosen so that an uncontended one-hop transfer takes the spec's ~80
// cycles from grant to delivery (62 + 8 beats * 2 + 1 hop * 2).
inline constexpr unsigned kCommandStages = 62;
// spec: 25.6 GB/s is one 128-byte transfer per 16 cycles.
inline constexpr unsigned kMicSlot = 16;
// spec: DMA takes the Local Store at most one cycle in eight.
inline constexpr unsigned kDmaLsSpacing = 8;
// spec: each direction of a ramp moves 8 bytes per cycle, so reads for sending,
// and writes of what arrives, are each at least this far apart.
inline constexpr unsigned kRampLsSpacing = 16;
// assumed: outbound packets an SPE may hold read but not yet on a ring.
inline constexpr unsigned kSendBuffers = 2;
// spec: off-chip latency range.
inline constexpr unsigned kDramLatencyMin = 500;
inline constexpr unsigned kDramLatencyMax = 1000;
// assumed: bus requests one MFC (or the PPE) may have in flight.
inline constexpr unsigned kMaxOutstanding = 16;
}  // namespace timing

struct InterconnectConfig {
  unsigned dram_latency = timing::kDramLatencyMin;  // 500..1000
};

enum class PacketStage : std::uint8_t {
  CommandWait,  // waiting for the command bus
  Command,      // numbered command and snoop stages (assumed)
  MicQueue,     // waiting for a DRAM bandwidth slot
  Dram,         // numbered DRAM access stages (assumed)
  LsRead,       // waiting to read the source Local Store into the ramp buffer
  RingWait,     // data waiting for a ring
  Ring,         // on a ring
  LsWait,       // delivered, waiting for the destination LS port
  Done
};

struct Packet {
  std::uint64_t id = 0;
  BusRequest request;
  PacketStage stage = PacketStage::CommandWait;
  StorageRegion region = StorageRegion::None;
  std::uint8_t target_spe = 0;  // Ls and Problem regions
  std::uint8_t source = 0;      // data path, as ring positions
  std::uint8_t destination = 0;
  std::uint8_t ring = 0;
  std::uint8_t hops = 0;
  std::uint16_t age = 0;     // stage number in Command, Dram and Ring
  std::uint64_t since = 0;   // cycle it began waiting in this stage
  std::uint64_t order = 0;   // position in the MIC or LS delivery queue
  std::uint32_t status = 0;  // atomic status
  LineData data{};

  friend bool operator==(const Packet&, const Packet&) = default;
};

struct InterconnectState {
  std::vector<Packet> packets;  // oldest first; capacity reserved up front
  // EIB cycle numbers from which each ramp and ring may be used again.
  std::array<std::uint64_t, timing::kElements> on_ramp_free{};
  std::array<std::uint64_t, timing::kElements> off_ramp_free{};
  std::array<std::uint64_t, timing::kRings> ring_free{};
  std::uint8_t command_last = 8;  // round-robin: SPE 0..7, then 8 for the PPE
  std::uint64_t mic_free = 0;     // cycle of the next DRAM slot
  std::array<std::uint64_t, 8> ls_dma_free{};  // cycle of each SPE's next DMA LS slot
  std::array<std::uint64_t, 8> ls_read_free{};   // outbound data
  std::array<std::uint64_t, 8> ls_write_free{};  // inbound data
  std::array<std::uint64_t, 8> sync_mark{};    // multisource sync: waits for ids below
  std::uint64_t next_id = 1;
  std::uint64_t next_order = 1;
  std::uint32_t ppe_outstanding = 0;

  friend bool operator==(const InterconnectState&, const InterconnectState&) = default;
};

struct InterconnectContext {
  std::uint64_t cycle = 0;
  InterconnectConfig config;
};

// The EIB and MIC's part of one SPU cycle. Adds the Local Store accesses it
// makes to `ls`, one entry per SPE.
void interconnect_cycle(InterconnectState& state, System& system,
                        const InterconnectContext& context,
                        std::array<MfcLsAccess, kMaxSpes>& ls);

// What an MFC may do this cycle, after interconnect_cycle.
MfcPorts interconnect_ports(InterconnectState& state, const SPEState& spe, unsigned index,
                            std::uint64_t cycle);

// Accepts a request. `data` matters for Putllc, Putlluc and PpeWrite.
void interconnect_send(InterconnectState& state, const System& system, const BusRequest& request,
                       const LineData& data);

}  // namespace spu
