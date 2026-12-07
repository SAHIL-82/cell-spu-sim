# Architecture

Status: approved; Phase 7 complete (see `PROGRESS.md`).

## 1. Targets and layout

```
include/spu/          public API: types, local_store, fixed_queue, state, observer, elf_loader,
                      exec, channels, system, machine, trace, report, spu (umbrella)
src/core/             spu_core    (Layer 1)
  local_store, elf_loader   (Vec128 and SPEState are header-only)
  isa/                decoder (holds the table), disassembler (the test encoder is spu/encoder.hpp)
  exec/               execute, step, integer, permute, loadstore, branch, control, float
  softfloat/          f32_ext, estimate (frest/frsqest/fi), convert, f64 (FPSCR layout in the header)
  channel/            channels, events (with the decrementer), mmio, isolation
  mfc/                queues (tag status), storage (RAM, aliases, snoop), engine (ordering,
                      lists, atomics)
src/timing/           spu_timing  (Layer 2)
  machine (clock, snapshot), pipeline (one SPU cycle), issue (scoreboard, forwarding, pipes),
  front_end (ILB, hints, LS pipeline and arbiter), eib, mic
src/trace/            spu_trace: names, jsonl and rpcs3 exporters, timing report
src/cli/              debugger and argument handling (spu_debugger), spu_cli
tests/                one directory per module, plus tests/e2e
references/           verified tables and provenance
```

Dependencies: `spu_cli` → `spu_trace` → `spu_timing` → `spu_core`. The event and observer *types*
are headers in `include/spu/` so that core can emit without linking `spu_trace`.

## 2. Core data structures

```cpp
struct Vec128 { alignas(16) std::array<uint8_t,16> b; };  // b[0] = most significant
                // u8(i) u16(i) u32(i) u64(i) / set_*: big-endian lanes on any host

struct SPEState {
  std::array<Vec128,128> gpr;
  LocalStore ls;                 // 256 KB bytes and LSLR
  uint32_t pc, srr0, status;     // SPU_NPC is a view of pc and the interrupt enable
  Fpscr fpscr;                   // 128 bits with reserved-bit mask
  bool interrupts_enabled;
  ChannelState channels;         // mailboxes, signals; counts follow queue occupancy
  EventState events; Decrementer decrementer;
  MfcState mfc;                  // 16-entry SPU queue, 8-entry proxy queue, staged params
  Reservation reservation;       // line EA, valid, 128-byte data
  IsolationPhase isolation;
};
```

`SPEState` is self-contained (no globals). A `Machine` (in `spu_timing`) owns 1–8 of them, the clock, a profile and main storage. Core acts on them through a `System` view (`spu/system.hpp`).

**Instruction table.** `cmake/GenerateIsa.cmake` turns `opcodes.tsv`, `aliases.tsv` and
`modifier_forms.tsv` into `spu/isa_tables.inc` at configure time. From it come the `Opcode` enum,
the `InsnInfo` array (format, opcode, pipe, unit, latencies per profile, register reads and writes)
and a `constexpr` 2,048-entry decode table indexed by `insn >> 21`; overlapping slots fail to
compile. Handlers are a second array indexed by `Opcode`.

## 3. Layer 1 / Layer 2 contract

An instruction is split into steps so that timing decides *when* each happens while core alone
decides *what* happens:

| Step | Core provides | Functional mode | Timing mode |
|---|---|---|---|
| decode | `DecodedInsn` | immediately | on entering issue |
| read operands | register list | immediately | register file or forwarding port |
| execute | pure `ExecResult(insn, operands)` | immediately | at issue; the result rides in the record |
| memory / channel | explicit `MemOp` / `ChannelOp` | immediately | LS array stage (port won at issue) / at issue |
| commit | `commit(result)` | immediately | writeback stage |

In timing mode the result rides in the stage latches and cannot be read or forwarded before its
unit's final stage. We do not model gate-level partial results inside FP or fixed-point units: that
data is not public.

Loads sample Local Store and stores modify it at their array stage, not at issue, so DMA
interleaving is visible and correct. Instructions younger than a taken or mispredicted branch are
flushed before commit.

A differential test runs every program in both modes and requires identical architectural traces
(except where results legitimately depend on time: decrementer, channel counts, DMA races).

## 4. Timing engine

### 4.1 Clock order

`Machine::step_cycle()` runs: interconnect (advance packets → DMA Local Store ports → MIC slot →
on ring cycles, data then command arbitration) → every MFC (SPE index order, `assumed`) →
isolation → decrementers → for each SPE: LS pipeline → fetch fills → DMA claims the LS port →
execution pipes (commit first-in) → issue → hint and instruction fetch arbitration.

### 4.2 Front end and issue

- ILB: 16-instruction issue buffer, 64-instruction inline prefetch, 32-instruction SMBTB.
- HBR is a state machine: `Idle → Pending(trigger, target) → Fetching → Ready`, covering the six
  rules. Static not-taken; 18-cycle mispredict penalty, which tests must show *emerging* from flush
  plus refill stages.
- Issue works on doubleword pairs. Stall reasons are an enum: `RawHazard`, `WawHazard`,
  `PipeConflict`, `DpFreeze`, `LsBusy`, `ChannelBlocked`, `IlbEmpty`, `HintStall`, `Sync`,
  `BranchFlush`, `ChannelRetry`. (`WawHazard` is unused: commit is in program order.)

### 4.3 Units

| Unit | Pipe | Latency | Source |
|---|---|---|---|
| simple fixed | even | 2 | ref |
| word shift/rotate, byte ops | even | 4 | ref |
| FP6 (SP add/mul/fma) | even | 6 | ref |
| FP7 (`fi`, conversions, 16-bit multiply, `fscrwr`) | even | 7 | ref |
| FPD `cell` | even | 13, both pipes frozen T+1..T+6 | ref |
| FPD `celledp` | even | 9, fully pipelined (exceptions: see below) | ref |
| permute, quadword shift, estimates | odd | 4 | ref |
| load / store | odd | 6 | ref |
| channel, SPR | odd | 6 | ref |
| branch hint | odd | 15 | ref |

Per-instruction values are in `references/opcodes.tsv`. On `celledp`, `dfma` is 9/0 (a decided
correction of the handbook), as are `fesd` and `frds` at 9/0 (GCC `spu.md`); `fscrrd` is 13/6 as
printed. The issue logic also models the handbook's retry: a channel
instruction within 5 cycles of another to the same channel is retried with a pipeline flush.

### 4.4 Local Store

One new access per cycle, priority DMA (128 B) > load/store (16 B) > instruction fetch (128 B).
Reads advance through `memdec, bank_dist, wordline, sense_amp, read_latch, writeback`; writes take
4 stages (`wacc`/`wtb`; the split between them is assumed). Each access records its activated
sub-arrays (4 or 16 of 128). Losers emit a stall event naming the winner.

## 5. MFC and interconnect

The MFC (core) is one state machine per command:
`Queued → ListFetch → Transfer → Drain → complete`, with `StallNotify` and immediate atomics. It
unrolls transfers into `BusRequest`s of at most 128 bytes, up to 16 in flight (`assumed`). The
interconnect (timing) carries each as a `Packet` and calls back into core to read, write and finish:

`CommandWait → Command → [MicQueue → Dram] → LsRead → RingWait → Ring → [MicQueue → Dram | LsWait]`

EIB: 4 rings (2 CW, 2 CCW), 12 elements, one ring cycle per 2 SPU cycles; 8-beat packets; shortest
way (at most 6 hops); at most 3 non-overlapping flows per ring, starts 3 ring cycles apart; one
on- and off-ramp per element; MIC first in data arbitration. One command grant per ring cycle caps
the bus at 204.8 GB/s (`assumed` mechanism). Element order: `references/eib_ring.tsv`.

Latency: command grant to delivery is `62 + 16 + 2 * hops` cycles uncontended (80 at one hop). The
62 command and snoop stages are `assumed`.

MIC: one FIFO for reads and writes, one 128-byte slot per 16 cycles (25.6 GB/s), then 500-1,000
configurable DRAM stages.

DMA side of each LS: accesses at least 8 cycles apart, and 16 apart in each direction.

Coherence: an atomic command takes effect at the end of its command stages, so they are ordered by
command bus grant. Other writes take effect on delivery (LS, MMIO) or at the end of the DRAM access.

## 6. Observability

```cpp
struct CycleEvent {          // fixed-size POD
  uint64_t cycle;
  uint8_t  spe;              // 0xFF = machine-wide
  Component comp;            // Fetch Ilb Hbr Issue RegFile Forward Pipe Branch Ls Channel
                             // Event Dec Mfc Eib Mic Mmio Iso Loader Diag
  EventKind kind;
  uint16_t flags;
  uint32_t pc, insn;
  uint64_t seq;              // dynamic instruction or DMA id
  std::array<uint64_t,4> args;   // meaning fixed per kind; documented in observer.hpp
};

class CycleObserver { virtual void on_event(const CycleEvent&) = 0; /* begin/end cycle */ };
```

Event kinds include: `FetchRequest/Beat`, `HintState`, `Issue`, `Stall(reason)`, `RegRead`,
`Bypass(port, producer)`, `StageEnter`, `RegWrite(old, new)`, `Flush`, `LsGrant`, `LsDeny`,
`LsStage`, `ChannelRead/Write/Block`, `EventRaise/Ack`, `DecTick`, `DmaState`, `EibGrant`, `EibHop`,
`ReservationSet/Lost`, `StatusChange`, `Warning`, `SegmentLoad`, `PcSet`.

`CycleSnapshot` is a read-only copy of all latches, queues, rings and arbiters at the end of cycle T.

Public control API: `step_cycle()`, `step_insn(spe)`, `run(limit)`, `snapshot()`,
`add_observer()`. (`run` is the debugger's; `Machine` has the rest.)

**JSONL**, one object per event, schema version in the first line:

```json
{"c":1042,"spe":0,"comp":"ls","kind":"ls_deny","seq":311,"pc":"0x120","insn":"0x0","flags":0,"loser":"load","winner":"dma","address":"0x400"}
```

`spe` is `null` for machine-wide events. The fields after `flags` are the event's `args`, named per
kind as in `observer.hpp`; addresses and register data are hex strings.

**Instruction trace** (`--trace-rpcs3`): `PC word mnemonic [rNNN=value]`, one stream per SPE. The
format is ours; producing the same lines from RPCS3 is left to the comparison. There is no binary
trace format.

**Timing report:** `TimingCollector` classifies each active SPU cycle as dual issue, single issue
or one lost-cycle cause, from events alone.

## 7. Verification

- Tables: every opcode round-trips encode → decode → disassemble; encodings are checked against
  vectors derived independently from the reference sources.
- Soft-float: directed boundary tests and seeded fuzzing against a separate exact-integer model in
  `tests/`. Host IEEE results are used only as a *test* oracle for F64 cases where they apply.
- Timing: hand-computed cycle tables for small kernels.
- Limits: no Cell hardware or `spu_timing` output is available here, so cycle accuracy is verified
  against the documented rules, not against silicon.

## 8. Roadmap

Each phase ends with passing tests (normal and sanitizer builds), updated `PROGRESS.md`, a
conventional commit and a push.

| Phase | Delivers | Exit criteria |
|---|---|---|
| 0 | CMake scaffold, GoogleTest, `references/` (opcodes, RRR fields, `frest`/`frsqest` LUTs, FPSCR map, latencies, MMIO, ring order) | builds clean; every table has source URL, revision and cross-check result |
| 1 | `SPEState`, `Vec128`, Local Store, SPU ELF loader, event stream | endian and loader tests, including malformed ELFs |
| 2 | instruction table, decoder, disassembler, non-FP handlers | all opcodes decode; per-instruction tests |
| 3 | soft-float, FPSCR, conversions, profile gating | boundary and fuzz tests |
| 4 | channels, events, decrementer, MMIO, MFC, isolation | blocking, ordering, list, atomic and erasure tests |
| 5 | issue, forwarding, units, ILB/HBR, LS pipeline and arbiter | cycle-exact pipeline tests; mode-differential test |
| 6 | multi-SPE clock, EIB, MIC | bandwidth ceilings, contention, repeat-run identical traces |
| 7 | CLI inspector, exporters, timing report, microbenchmarks | SGEMM/dot-product, hinted loop, lock-line mutex pass end to end |

## 9. Open items and known limits

- **Instruction count.** 199, not the spec's 204: five of those are binutils names that reuse
  other opcodes. Aliases and `D`/`E`/`C`/`P` modifier forms are separate tables.
- **Estimate tables** have a single source (RPCS3); they pass behavioural tests against the ISA bound.
- **Isolation loading.** The hardware root key and decryption format are unavailable. We model the
  state machine, access blocking and erasure, with a pluggable authenticator.
- **Undocumented behaviour** (the early-silicon `hbr` bug, `cflts`/`cfltu` outside the probed range,
  MFC internal timing) is not guessed: it is warned, or marked `assumed`.
- **Address translation.** The MFC MMU/TLB is not in the checklist; effective addresses are treated
  as flat (main storage plus aliased Local Stores).
- **MMIO.** Problem-state and privileged-2 registers are separate address areas.
- **Test programs.** Without an SPU cross-toolchain, tests are built with our own table-driven
  encoder and a minimal ELF writer.
