#pragma once

#include <array>
#include <cstdint>

#include "spu/fixed_queue.hpp"
#include "spu/local_store.hpp"
#include "spu/types.hpp"

// Architectural state of one SPE. Data only: the instructions, channels and MFC
// that act on it arrive in later phases. Channel counts are not stored where
// they follow from a queue's occupancy.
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

// Mailboxes and signal notification. A one-entry queue is a value plus its
// "present" flag.
struct ChannelState {
  FixedQueue<std::uint32_t, kInMboxDepth> in_mbox;
  FixedQueue<std::uint32_t, 1> out_mbox;
  FixedQueue<std::uint32_t, 1> out_intr_mbox;
  FixedQueue<std::uint32_t, 1> signal1;
  FixedQueue<std::uint32_t, 1> signal2;

  friend bool operator==(const ChannelState&, const ChannelState&) = default;
};

struct EventState {
  std::uint32_t pending = 0;
  std::uint32_t mask = 0;
  bool count = false;  // SPU_RdEventStat channel count

  friend bool operator==(const EventState&, const EventState&) = default;
};

struct Decrementer {
  std::uint32_t value = 0;
  bool running = false;

  friend bool operator==(const Decrementer&, const Decrementer&) = default;
};

struct MfcCommand {
  std::uint32_t lsa = 0;
  std::uint32_t eah = 0;
  std::uint32_t eal = 0;  // list commands: Local Store address of the list
  std::uint32_t size = 0;
  std::uint8_t tag = 0;
  std::uint8_t opcode = 0;
  std::uint8_t tclass = 0;
  std::uint8_t rclass = 0;
  std::uint64_t id = 0;  // for traces

  friend bool operator==(const MfcCommand&, const MfcCommand&) = default;
};

struct MfcState {
  MfcCommand staged;  // parameters written so far through channels
  FixedQueue<MfcCommand, kMfcQueueDepth> queue;
  FixedQueue<MfcCommand, kMfcProxyQueueDepth> proxy_queue;

  std::uint32_t tag_mask = 0;
  FixedQueue<std::uint32_t, 1> tag_update;  // pending update condition
  FixedQueue<std::uint32_t, 1> tag_status;
  FixedQueue<std::uint32_t, 1> list_stall_status;
  FixedQueue<std::uint32_t, 1> atomic_status;
  bool ms_sync_pending = false;

  std::uint32_t proxy_query_type = 0;
  std::uint32_t proxy_query_mask = 0;

  friend bool operator==(const MfcState&, const MfcState&) = default;
};

struct Reservation {
  bool valid = false;
  std::uint64_t ea = 0;
  std::array<std::uint8_t, kLsLineBytes> data{};

  friend bool operator==(const Reservation&, const Reservation&) = default;
};

enum class IsolationPhase : std::uint8_t { Normal, Loading, Isolated, Exiting };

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
  Reservation reservation;
  IsolationPhase isolation = IsolationPhase::Normal;
  std::uint64_t instructions = 0;  // instructions completed; the trace sequence number

  friend bool operator==(const SPEState&, const SPEState&) = default;
};

}  // namespace spu
