#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <vector>

// Observability types. Header-only so that spu_core can emit events without
// linking the timing or trace libraries. Observers receive const data and must
// not modify the machine they observe.
namespace spu {

inline constexpr std::uint8_t kMachineWide = 0xFF;

enum class Component : std::uint8_t {
  Fetch, Ilb, Hbr, Issue, RegFile, Forward, Pipe, Branch, Ls, Channel,
  Event, Dec, Mfc, Eib, Mic, Mmio, Iso, Loader, Diag
};

// The meaning of CycleEvent::args is fixed per kind and documented here by the
// phase that first emits the kind.
enum class EventKind : std::uint8_t {
  FetchRequest, FetchBeat, HintState, Issue,
  Stall,  // args[0] = StallReason
  RegRead, Bypass, StageEnter, RegWrite, Flush, LsGrant, LsDeny, LsStage,
  ChannelRead, ChannelWrite, ChannelBlock, EventRaise, EventAck, DecTick,
  DmaState, EibGrant, EibHop, ReservationSet, ReservationLost, StatusChange,
  Warning,
  SegmentLoad,  // args = {LS address, file bytes, memory bytes, header index}
  PcSet,        // args = {old PC, new PC}
  // Functional execution (Phase 2). pc, insn and seq identify the instruction.
  // Also emitted there:
  //   RegWrite      flags = register; args = {old hi, old lo, new hi, new lo}
  //   StatusChange  args = {old, new}
  //   ChannelRead, ChannelWrite  args = {channel, value}
  //   ChannelBlock  args = {channel}
  //   Warning       args = {WarningCode, detail}
  InsnExecute,  // flags = kInsn*; args = {Opcode, next PC, status after}
  MemRead,      // args = {LS address, data hi, data lo}
  MemWrite,     // args = {LS address, data hi, data lo}
  InterruptEnable,  // args = {old, new}
  FpscrChange,      // args = {old hi, old lo, new hi, new lo}
  // Channels, events, MFC, MMIO and isolation (Phase 4). Also emitted there:
  //   EventRaise  args = {bits raised, pending after, count after}
  //   EventAck    args = {bits written, pending after, count after}
  //   DecTick     args = {value, running}
  //   DmaState    seq = command id; flags = 1 for the proxy queue;
  //               args = {DmaPhase, opcode | tag << 16, EA, LSA | size << 32}
  //   ReservationSet, ReservationLost  args = {line EA}
  DecState,       // decrementer written or stopped; args = {value, running}
  MfcFaulted,     // seq = command id; args = {MfcFault, opcode}
  TagStatus,      // args = {status, tag mask}
  MmioRead,       // args = {area, offset, value}
  MmioWrite,      // args = {area, offset, value}
  IsoTransition,  // args = {old IsolationPhase, new IsolationPhase, status}
  IsoBlocked,     // external access refused; args = {EA or LSA, bytes, is write}
  Interrupt,      // SPU interrupt taken; args = {SRR0}
  // Interconnect (Phase 6). seq = packet id; spe = requesting SPE, or
  // kMachineWide for the PPE. Elements are ring positions (eib_ring.tsv).
  //   EibGrant  args = {ring, source | destination << 8, hops, bytes}
  //   EibHop    args = {ring, element reached, hops done, hops}
  EibCommand,    // command bus grant; args = {BusOp, EA, bytes}
  EibDeny,       // ready but not granted; args = {EibBlock, source, destination}
  EibDelivered,  // transfer complete; args = {BusOp, EA, LSA, bytes}
  MicQueued,     // args = {EA, bytes, queue depth, is write}
  MicGrant,      // DRAM bandwidth slot taken; args = {EA, bytes, queue depth, is write}
  MicWait,       // queue held by bandwidth; args = {queue depth, next free cycle}
  MicDone,       // DRAM access over; args = {EA, bytes, is write}
  // spe = the SPE that lost its reservation; args = {line EA, writer, write EA, bytes}
  SnoopInvalidate
};

enum class EibBlock : std::uint8_t {
  OnRamp,       // the source is still injecting
  OffRamp,      // the destination would still be receiving
  RingBusy,     // overlap, 3 flows, or a start less than 3 EIB cycles ago
  LsPort,       // outbound data is waiting to be read from Local Store
  LsDeliver,    // arrived data is waiting to be written to Local Store
  CommandBus    // another requester took this ring cycle's command grant
};

enum class DmaPhase : std::uint8_t {
  Enqueue, Start, ListElement, Packet, Stall, Resume, Complete
};

// InsnExecute flags. A taken branch's target is the next PC.
inline constexpr std::uint16_t kInsnIsBranch = 1;
inline constexpr std::uint16_t kInsnBranchTaken = 2;

enum class WarningCode : std::uint8_t {
  Unimplemented,     // detail = Opcode
  BothInterruptBits,  // an indirect branch with D and E set
  // cflts/cfltu with I8 <= 14 and a shift of 264 or more: retail hardware leaves
  // its saturating path (ref: project spec). args = {code, Opcode, lane mask, I8}
  ConvertUnmodeled,
  BadMmioAccess,      // detail = offset
  BadTagUpdate,       // reserved MFC_WrTagUpdate condition; detail = value
  // rdch or wrch of a reserved channel. args = {code, channel, value written,
  // 1 for a write}
  ReservedChannel,
  // rdch of a write-only channel, or wrch to a read-only one. Same args.
  WrongChannelDirection
};

enum class StallReason : std::uint8_t {
  RawHazard, WawHazard, PipeConflict, DpFreeze, LsBusy, ChannelBlocked,
  IlbEmpty, HintStall, Sync, BranchFlush, ChannelRetry
};

// Timing events (Phase 5). pc, insn and seq identify the instruction.
//   Issue       flags = kIssueDual on the second of a pair; args = {pipe, slot}
//   Stall       args = {StallReason, pipe, register or channel}
//   RegRead     args = {register, port}
//   Bypass      args = {register, port, producer seq, producer stage}
//   StageEnter  args = {pipe, stage, result latency}
//   Flush       args = {FlushReason, target}
//   FetchRequest, FetchBeat  args = {LsClient, LS address}
//   HintState   args = {HintPhase, trigger address, target address}
//   LsGrant     args = {LsClient, address, bytes, first sub-array | count << 8}
//   LsDeny      args = {loser LsClient, winner LsClient, address}
//   LsStage     args = {LsClient, stage, address, 1 for a write}
inline constexpr std::uint16_t kIssueDual = 1;

enum class LsClient : std::uint8_t { None, Dma, Load, Store, Hint, FlushFetch, InlineFetch };
enum class HintPhase : std::uint8_t { Armed, Ready, Hit, Stall, Ignored, Cancelled };
enum class FlushReason : std::uint8_t { Start, Mispredict, ChannelRetry, Sync, Interrupt };

struct CycleEvent {
  std::uint64_t cycle = 0;  // stamped by CycleEventStream
  std::uint64_t seq = 0;    // dynamic instruction or DMA id
  std::array<std::uint64_t, 4> args{};
  std::uint32_t pc = 0;
  std::uint32_t insn = 0;
  std::uint16_t flags = 0;
  std::uint8_t spe = kMachineWide;
  Component comp = Component::Diag;
  EventKind kind = EventKind::Warning;

  friend bool operator==(const CycleEvent&, const CycleEvent&) = default;
};
static_assert(std::is_trivially_copyable_v<CycleEvent>);

class CycleObserver {
 public:
  virtual ~CycleObserver() = default;
  virtual void on_cycle_begin(std::uint64_t /*cycle*/) {}
  virtual void on_event(const CycleEvent& event) = 0;
  virtual void on_cycle_end(std::uint64_t /*cycle*/) {}
};

// Fans events out to observers in the order they were added. It does not
// allocate, and does not own its observers: they must outlive it.
//
// An event emitted between steps (a host action such as loading a program) is
// stamped with the number of the next cycle to be simulated.
class CycleEventStream {
 public:
  static constexpr std::size_t kMaxObservers = 8;

  bool add_observer(CycleObserver& observer) {
    if (count_ == kMaxObservers) return false;
    observers_[count_++] = &observer;
    return true;
  }
  // Lets an emitter skip building events nobody will receive.
  bool enabled() const { return count_ != 0; }

  void begin_cycle(std::uint64_t cycle) {
    cycle_ = cycle;
    for (std::size_t i = 0; i < count_; ++i) observers_[i]->on_cycle_begin(cycle);
  }
  void emit(CycleEvent event) {
    event.cycle = cycle_;
    for (std::size_t i = 0; i < count_; ++i) observers_[i]->on_event(event);
  }
  void end_cycle() {
    for (std::size_t i = 0; i < count_; ++i) observers_[i]->on_cycle_end(cycle_);
    ++cycle_;
  }

 private:
  std::array<CycleObserver*, kMaxObservers> observers_{};
  std::size_t count_ = 0;
  std::uint64_t cycle_ = 0;
};

// Keeps every event in memory.
class EventRecorder final : public CycleObserver {
 public:
  void on_event(const CycleEvent& event) override { events.push_back(event); }
  std::vector<CycleEvent> events;
};

}  // namespace spu
