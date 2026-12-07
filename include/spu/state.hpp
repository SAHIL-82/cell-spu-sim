#pragma once

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>

#include "spu/fixed_queue.hpp"
#include "spu/local_store.hpp"
#include "spu/types.hpp"

// Architectural state of one SPE. Data only: exec.hpp, channels.hpp and
// system.hpp act on it.
namespace spu {

// SPU_Status bits (ref: spu_status.tsv).
namespace status {
inline constexpr std::uint32_t kRunning = 0x001;
inline constexpr std::uint32_t kStoppedByStop = 0x002;
inline constexpr std::uint32_t kStoppedByHalt = 0x004;
inline constexpr std::uint32_t kWaitingForChannel = 0x008;
inline constexpr std::uint32_t kSingleStep = 0x010;
inline constexpr std::uint32_t kInvalidInstruction = 0x020;
inline constexpr std::uint32_t kInvalidChannel = 0x040;
inline constexpr std::uint32_t kIsolated = 0x080;
inline constexpr std::uint32_t kIsolatedLoadStatus = 0x200;
inline constexpr std::uint32_t kIsolatedExitStatus = 0x400;
}  // namespace status

// ref: channels.tsv
inline constexpr std::size_t kInMboxDepth = 4;
inline constexpr std::size_t kMfcQueueDepth = 16;
inline constexpr std::size_t kMfcProxyQueueDepth = 8;  // spec

// Event bits (ref: events.tsv).
namespace event {
inline constexpr std::uint32_t kMs = 0x1000, kA = 0x0800, kLr = 0x0400, kS1 = 0x0200,
                               kS2 = 0x0100, kLe = 0x0080, kMe = 0x0040, kTm = 0x0020,
                               kMb = 0x0010, kQv = 0x0008, kSn = 0x0002, kTg = 0x0001;
inline constexpr std::uint32_t kAll = 0x1FFB;
}  // namespace event

// 128-bit FP status and control register. Unused bits read as zero.
class Fpscr {
 public:
  // Implemented bits (ref: fpscr.tsv).
  static constexpr Vec128 implemented_mask() {
    return Vec128::from_words(0x00000F07, 0x00003F07, 0x00003F07, 0x00000F07);
  }

  const Vec128& value() const { return value_; }
  void write(const Vec128& v) {
    const Vec128 mask = implemented_mask();
    for (unsigned i = 0; i < 16; ++i)
      value_.b[i] = static_cast<std::uint8_t>(v.b[i] & mask.b[i]);
  }

  // Sets sticky flags. Only an explicit write clears them.
  void raise(const Vec128& bits) {
    const Vec128 mask = implemented_mask();
    for (unsigned i = 0; i < 16; ++i)
      value_.b[i] = static_cast<std::uint8_t>(value_.b[i] | (bits.b[i] & mask.b[i]));
  }

  friend bool operator==(const Fpscr&, const Fpscr&) = default;

 private:
  Vec128 value_{};
};

// A channel's data and count, kept apart because privileged software restores
// them separately (CBEA 16.3). Oldest entry first.
template <std::size_t N>
struct ChannelFifo {
  std::array<std::uint32_t, N> data{};
  std::uint32_t count = 0;  // entries present

  static constexpr std::size_t capacity() { return N; }
  std::size_t size() const { return count; }
  bool empty() const { return count == 0; }
  bool full() const { return count >= N; }
  std::uint32_t front() const { return data[0]; }
  // Returns false, changing nothing, when full.
  bool push(std::uint32_t value) {
    if (full()) return false;
    data[count++] = value;
    return true;
  }
  std::uint32_t pop() {
    assert(count != 0);
    const std::uint32_t value = data[0];
    for (std::size_t i = 1; i < N; ++i) data[i - 1] = data[i];
    data[N - 1] = 0;
    --count;
    return value;
  }

  friend bool operator==(const ChannelFifo&, const ChannelFifo&) = default;
};

// Mailboxes and signal notification. For the outbound mailboxes `count` is the
// occupancy; their channel count is the free space.
struct ChannelState {
  ChannelFifo<kInMboxDepth> in_mbox;
  ChannelFifo<1> out_mbox;
  ChannelFifo<1> out_intr_mbox;
  ChannelFifo<1> signal1;
  ChannelFifo<1> signal2;

  friend bool operator==(const ChannelState&, const ChannelState&) = default;
};

struct EventState {
  std::uint32_t pending = 0;
  std::uint32_t mask = 0;
  std::uint32_t count = 0;  // SPU_RdEventStat channel count, 0 or 1

  friend bool operator==(const EventState&, const EventState&) = default;
};

struct Decrementer {
  std::uint32_t value = 0;
  bool running = false;

  friend bool operator==(const Decrementer&, const Decrementer&) = default;
};

// Parameters of an MFC command as written; checked when the MFC processes it.
struct MfcCommand {
  std::uint32_t lsa = 0;
  std::uint32_t eah = 0;
  std::uint32_t eal = 0;  // list commands: Local Store address of the list
  std::uint32_t size = 0;
  std::uint32_t tag = 0;
  std::uint16_t opcode = 0;
  std::uint8_t tclass = 0;
  std::uint8_t rclass = 0;
  std::uint64_t id = 0;  // enqueue order, and the trace sequence number

  friend bool operator==(const MfcCommand&, const MfcCommand&) = default;
};

enum class MfcStage : std::uint8_t {
  Queued,       // not yet checked, or waiting for ordering
  ListFetch,    // next list element is to be read from Local Store
  Transfer,     // unrolling the current transfer or element into bus requests
  Drain,        // waiting for its packets to be delivered
  StallNotify,  // waiting for MFC_WrListStallAck
};

// One queue slot and the progress of its command.
struct MfcEntry {
  MfcCommand cmd;
  MfcStage stage = MfcStage::Queued;
  std::uint64_t ea = 0;        // start of the current transfer or element
  std::uint32_t lsa = 0;       // start of its Local Store side
  std::uint32_t size = 0;      // its length
  std::uint32_t done = 0;      // bytes unrolled into bus requests
  std::uint32_t in_flight = 0;  // bus requests not yet delivered
  std::uint32_t list_addr = 0;  // LS address of the next element
  std::uint32_t list_left = 0;  // list bytes not yet fetched
  bool stall_after = false;     // the current element has the stall-and-notify flag

  friend bool operator==(const MfcEntry&, const MfcEntry&) = default;
};

enum class MfcFault : std::uint8_t {
  None,
  Alignment,       // DMA or list alignment or size error
  InvalidCommand,  // opcode, tag, or a command the queue does not accept
  AtomicPending,   // second immediate atomic command while one is pending
  Storage,         // effective address maps to nothing
};

struct MfcState {
  MfcCommand staged;  // parameters written so far through channels
  FixedQueue<MfcEntry, kMfcQueueDepth> queue;
  FixedQueue<MfcEntry, kMfcProxyQueueDepth> proxy_queue;
  // getllar, putllc or putlluc awaiting execution. It uses a queue slot.
  FixedQueue<MfcCommand, 1> atomic;
  bool atomic_issued = false;     // it is on the bus
  std::uint32_t outstanding = 0;  // queued-command bus requests in flight

  std::uint32_t tag_mask = 0;
  std::uint32_t tag_update = 0;  // pending condition: 0 none, 1 any, 2 all
  ChannelFifo<1> tag_status;
  ChannelFifo<1> list_stall_status;
  ChannelFifo<1> atomic_status;
  bool ms_sync_pending = false;       // channel 9
  bool ms_sync_mmio_pending = false;  // MFC_MSSync; independent of the channel

  MfcCommand proxy_staged;
  std::uint32_t proxy_step = 0;  // position in the MMIO enqueue sequence
  std::uint32_t proxy_query_type = 0;
  std::uint32_t proxy_query_mask = 0;

  bool queue_suspended = false;
  bool proxy_suspended = false;
  MfcFault fault = MfcFault::None;
  std::uint64_t fault_id = 0;

  std::uint64_t next_id = 1;
  std::uint64_t last_served = 0;  // round-robin position (assumed policy)

  friend bool operator==(const MfcState&, const MfcState&) = default;
};

struct Reservation {
  bool valid = false;
  std::uint64_t ea = 0;
  std::array<std::uint8_t, kLsLineBytes> data{};

  friend bool operator==(const Reservation&, const Reservation&) = default;
};

// CBEA figure 11-1. Running or stopped within a phase is SPU_Status[R].
enum class IsolationPhase : std::uint8_t { Normal, Loading, LoadFailed, Isolated, Exiting };

// SPU_PrivCntl, SPU_RunCntl and SPU_Cfg as last written.
struct ControlState {
  std::uint32_t run_cntl = 0;
  std::uint32_t priv_cntl = 0;  // bit 0 single step, bit 2 isolation load enable
  std::uint32_t cfg = 0;        // bit 0 signal 1 OR mode, bit 1 signal 2
  std::uint32_t channel_index = 0;
  std::uint32_t channel_cursor = 0;  // FIFO entry of the channel access facility

  friend bool operator==(const ControlState&, const ControlState&) = default;
};

struct SPEState {
  std::array<Vec128, kNumGprs> gpr{};
  LocalStore ls;  // includes LSLR
  std::uint32_t pc = 0;
  std::uint32_t srr0 = 0;
  std::uint32_t status = 0;
  bool interrupts_enabled = false;
  Fpscr fpscr;
  ChannelState channels;
  EventState events;
  Decrementer decrementer;
  MfcState mfc;
  // Raised when the MFC is purged or reset: packets of an older epoch are dead.
  std::uint32_t mfc_epoch = 0;
  Reservation reservation;
  ControlState control;
  IsolationPhase isolation = IsolationPhase::Normal;
  std::uint64_t instructions = 0;  // instructions completed; the trace sequence number
  // Set while a clocked pipeline holds this SPU. A stop request then waits in
  // stop_requested until the pipeline has drained, and SPU_Status stays running.
  bool pipeline_active = false;
  bool stop_requested = false;

  friend bool operator==(const SPEState&, const SPEState&) = default;
};

}  // namespace spu
