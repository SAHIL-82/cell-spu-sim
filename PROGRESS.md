# Progress

| Phase | State |
|---|---|
| 0 Scaffold and references | **done** (2026-12-07) |
| 1 State, vectors, Local Store, ELF, event stream | **done** (2026-12-07) |
| 2 Decoder and integer semantics | **done** (2026-12-07) |
| 3 Soft-float | **done** (2026-12-07) |
| 4 Channels, MFC, isolation | **done** (2026-12-07) |
| 5 SPU timing | **done** (2026-12-07), reviewed |
| 6 Multi-SPE, EIB, MIC | **done** (2026-12-07) |
| 7 CLI and end-to-end | **done** (2026-12-07), awaiting review |

## Phase 0

Delivered: CMake/C++20 scaffold (`spu_core` holds only a version function), GoogleTest 1.17.0,
`CLAUDE.md`, `ARCHITECTURE.md`, and `references/` with provenance.

Tests: 18, all passing in the RelWithDebInfo and ASan+UBSan builds (macOS arm64, Apple clang 21).
Not yet built on Linux x86-64. One compiler warning comes from GoogleTest's own sources.

### Verified

- 199 instructions, 9 formats: binutils, RPCS3 and ISA v1.2 agree on opcodes; pipes agree with the
  handbook; the 2,048-slot expansion has no overlaps.
- RRR fields: `RT` 4:10, `RC` 25:31 (ISA).
- FPSCR 128-bit map (ISA 9.3).
- Latencies for both profiles, channels, events, MMIO, MFC opcodes, EIB ring order.
- `frest`/`frsqest` tables: every mantissa meets the ISA 1 ulp bound after one Newton-Raphson step.

### Limits

- The estimate tables come from RPCS3 only. The sweeps show they are consistent with the ISA bound,
  not that they are bit-identical to silicon: other tables could meet the same bound.
- Channel, MMIO, event, status, MFC, FPSCR and ring tables were transcribed by hand; their tests
  check internal consistency, not the source documents.

Spec differences found are listed in `references/PROVENANCE.md`.

## Phase 1

Delivered: `Vec128`, `LocalStore` (with bank/sub-array helpers), `SPEState`, the SPU ELF32 loader,
`CycleEvent` / `CycleEventStream`, and `Machine` with its clock and `CycleSnapshot` (first code in
`spu_timing`). `dfma` on `celledp` corrected to 9/0.

Tests: 58, all passing on macOS arm64 (RelWithDebInfo and ASan+UBSan) and as x86-64 under Rosetta
(ASan+UBSan). Still not built on Linux. The one compiler warning is in GoogleTest's sources.

### Verified

- Big-endian lanes, MSB-0 bits and preferred slots on both host architectures.
- Load/store address masking, LSLR aliasing, wrap at the top of Local Store.
- Status bits, queue depths and FPSCR implemented bits match `references/`.
- ELF: every rejection reason; a failed load changes nothing; every truncation and 20,000 random
  corruptions pass under the sanitizers.
- Observing a run does not change its resulting state.

### Edge cases

- Program headers, offsets and sizes are checked in 64 bits: 32-bit sums could wrap.
- Segments are never wrapped around Local Store, unlike run-time accesses.
- Overlay executables (`PF_OVERLAY`) and overlapping segments are rejected, not half-loaded.
- LSLR is truncated to 18 bits, so no value can index outside the array.

### Limits

- `step_cycle()` only advances the clock; no component is attached yet.
- No SPU toolchain: the loader is tested with images from `tests/support/elf_writer.hpp`, not with
  compiler output.
- The mapping of addresses to particular sub-arrays is `assumed`; only the counts, banks and 1/8
  activation come from the spec.
- Host writes through `Machine::spe()` emit no events.
- `SPEState` is data only. Channel counts, events and isolation behaviour are Phase 4.
- `CycleSnapshot` copies all of each SPE, 256 KB of Local Store included.

## Phase 2

Delivered: the instruction table generated from `references/`, the 2,048-entry decoder, the
disassembler, a table-driven encoder, and functional execution (`execute`, `step_insn`, `run`) of
the 166 instructions that are not floating point. The 33 floating-point instructions are stubs
(Phase 3); `rdch`, `wrch` and `rchcnt` act through `ChannelInterface` (Phase 4). Without an
implementation they return `Unimplemented` and change nothing.

Tests: 116, all passing on macOS arm64 (RelWithDebInfo and ASan+UBSan) and as x86-64 under Rosetta
(ASan+UBSan). Still not built on Linux.

### Verified

- Table equals `opcodes.tsv` row for row; every opcode decodes under several operand patterns, and
  every unassigned slot is invalid.
- RRR fields `RT` 4:10, `RB` 11:17, `RA` 18:24, `RC` 25:31 (ISA, binutils and RPCS3 agree).
- Element shifts and rotates against a bit-by-bit transcription of the ISA pseudocode; quadword
  forms over every count.
- Every implemented instruction depends on exactly the registers the table lists.
- A hand-assembled kernel runs from an ELF image; observing it does not change the result.

### Edge cases

- `rotqmbybi` negates the extracted field (bits 24:28), not the register.
- Right shifts negate the count modulo 64 (words) or 32 (halfwords); counts of 32 or 16 and more
  give zero or the sign, never the host's masked shift.
- `bisled` writes the link register whether or not it branches.
- `bisl` reads its target before writing the link, so `RT` may equal `RA`.
- The D and E bits act only on taken branches.
- `addx`, `sfx`, `cgx`, `bgx` use only bit 31 of each `RT` word.
- `sumb` puts the sum of `RB`'s bytes in the left halfword, `RA`'s in the right.

### Assumed behaviour (the ISA does not fix it)

- An invalid instruction leaves the PC on the faulting word.
- Halts are precise: the SPU stops at the halt, PC after it.
- D and E both set (undefined in the ISA): interrupt state unchanged, warning event.
- `stopd` signals 0x3FFF (from RPCS3, not the ISA).

### Limits

- No differential run against RPCS3 or hardware yet; only the event records for one exist.
- Profile gating (the five PowerXCell-only compares) arrives with the floating point in Phase 3.
- Interrupts are not delivered: only the enable state and `iret` exist (Phase 4).

## Phase 3

Delivered: integer-only floating point in `src/core/softfloat/` (extended-range single, estimates
and `fi`, scaled conversions, IEEE double), all 33 FP instructions, the 128-bit FPSCR, and profile
gating of the five PowerXCell 8i compares. `StepOptions::profile` selects it; `Machine` passes its
own. New events: `FpscrChange`, warning `ConvertUnmodeled`. Only `rdch`, `wrch` and `rchcnt` still
need an interface (Phase 4).

Tests: 152, all passing on macOS arm64 (RelWithDebInfo and ASan+UBSan). The 151 before the review
fixes also passed as x86-64 under Rosetta (ASan+UBSan); local Rosetta builds have since been
dropped. Still not built on Linux.

Review fixes: `Machine::step_insn` now passes the machine's profile (it ran everything as `cell`),
and configuration fails if an estimate table has the wrong number of rows.

### Verified

- Single `fa fs fm fma fms fnms`: values and OVF/UNF/DIFF against a wide fixed-point model
  (`tests/support/exact_model.hpp`) on boundary operands.
- Double `dfa dfs dfm dfma dfms`: values and flags against the same kind of model in all four
  rounding modes (finite operands); nearest mode also against the host FPU.
- ISA code sequences on sampled inputs: reciprocal and reciprocal root meet the 1 ulp bound; the
  zero-input statements of ISA p. 215-218, including the `0x000ff53c` denormal split, hold.
- `stop` and `stopd` resume at `PC + 4 & LSLR`.

### Edge cases

- Single overflow is judged before rounding: `Smax` plus anything sets OVF although the truncated
  value is `Smax`.
- The fused product is exact, so `Smin - Smin*Smin` underflows to +0.
- `frest` of zero is not `0x7FFFFFFF`; the ISA sequence that follows it saturates to that value.
  `frest` keeps the sign, so the sequence on `-0` gives `0xFFFFFFFF`.
- `fi` renormalizes when the interpolated significand drops below 1 (no table output does).
- Double underflow is tiny-before-rounding and inexact; an exact denormal result sets no flag.
- `dfnma`/`dfnms` negate after rounding, and never negate a NaN.
- `fesd` reads, and `frds` writes, the left word of each doubleword.

### Assumed behaviour

- DP denormal operands and default NaN on PowerXCell 8i (see `references/PROVENANCE.md`).
- A flushed denormal sets DENORM, not also INV; the DP compares flush and set it too.
- Any NaN operand sets the NaN flag, even one equal to the default NaN. Infinity times zero sets INV
  even with a NaN addend.
- DIFF for `fi` counts both of its operand words, read as single-precision values.
- Conversion scales outside 0..127 (undefined in the ISA) use the same arithmetic.
- `cflts`/`cfltu` in the unmodeled hardware range return the ISA's saturated value, with a warning,
  on both profiles.

### Limits

- Nothing has been compared with hardware or RPCS3. The ISA allows implementations to differ.
- The estimate tables still have one source (RPCS3).
- The unmodeled conversion range comes from the project spec's account of third-party probes; the
  probes themselves were not retrieved.

## Phase 4

Delivered: `ChannelUnit` (channels 0-30), event facility, decrementer, SPU interrupts, mailboxes,
signals, problem-state and privilege-2 MMIO, main storage with aliased SPE areas, the SPU and proxy
MFC queues (single, list, stall-and-notify, atomic), and the isolation state machine. All 199
instructions now execute. `Machine::step_cycle()` drives the MFCs, isolation and decrementers.

Tests: 207, all passing on macOS arm64 (RelWithDebInfo and ASan+UBSan). Not built on Linux or
x86-64 since Phase 3's review fixes.

### Verified (against CBEA / PH text and `references/`)

- Every channel's direction, initial count and blocking; reserved channels.
- Mailbox depths and overrun; signal overwrite/OR; event pending, mask, ack and count.
- `Tm` acknowledgment: stops the decrementer only when `Tm` is masked, pending or not.
- DMA size and alignment faults; fence, tag barrier, `barrier`; tag status immediate/any/all.
- Lists up to 2,048 elements, stall-and-notify and resume; proxy sequence and status codes.
- `getllar`/`putllc` contention among 4 SPEs, `Lr` from PPE, DMA and `putqlluc` writes.
- Isolation access blocking and erasure; snapshots identical with and without observers.

Where the sources disagree with the PDF: `references/PROVENANCE.md` items 8-15.

### Edge cases

- A full inbound mailbox overwrites its newest entry, not its oldest.
- Channel data and count are separate state: the context-restore facility writes them separately.
- Immediate atomics occupy a queue slot but are not queued or tagged.
- A short list element takes the EA's offset within the quadword; the next starts on a quadword.
- The stall flag on the last list element is ignored.
- A proxy-queue fault suspends both queues; an SPU-queue fault only its own.

### Assumed behaviour

- MFC: one action per step, round-robin among eligible commands, SPE index order within a cycle,
  128-byte packets bounded by EA lines, multisource sync done at the next step.
- Decrementer period 40 SPU cycles; SPE area base `0x20000000000`; isolated area below `0x3E000`.
- Atomics ignore the low 7 address bits; `putlluc` and `putqlluc` drop the own reservation; so does
  the owner's DMA put to the line (without `Lr`).
- Blocked external accesses to an isolated area read zeros and drop writes.
- Reserved tag-update condition 3 is ignored; reading an empty outbound mailbox gives 0.

### Limits

- Nothing compared with hardware or RPCS3.
- No MMU: effective addresses are flat. No PPE interrupt delivery or interrupt status registers.
- `MFC_CNTL` and class registers are absent from `mmio.tsv`; fault recovery is
  `Machine::purge_mfc`. SL1 cache commands (`sdcr*`) are rejected as invalid.
- SPU stores (`stqd` etc.) into a line reserved through the Local Store alias do not break the
  reservation.
- Isolated loading uses a host-supplied authenticator; there is no RNG or persistent storage.
- `CycleSnapshot` also copies main storage (1 MiB by default).

## Phase 5

Delivered: `step_cycle()` executes SPUs. Doubleword dual issue, register scoreboard with
forwarding, in-order commit at the register-file stage, the Cell DP freeze, the 3.5-line ILB, the
one-entry branch target buffer with `hbr`/`hbra`/`hbrr`/`hbrp`, `sync`/`dsync`, the channel retry,
and the single-ported Local Store with its 6- and 4-stage pipelines and 3-level priority. Core's
`step_insn` is now a composition of functions the timing layer calls at their own cycles
(`exec.hpp`). Reserved and wrong-direction channel accesses now behave as retail hardware. `fesd`/`frds` on `celledp` are 9/0
(`references/PROVENANCE.md` item 4).

Tests: 254, all passing on macOS arm64 (RelWithDebInfo and ASan+UBSan). Not built on Linux or
x86-64.

### Verified (hand-computed cycle counts)

- Handbook issue examples B-2, B-3, B-4; latencies 2, 4, 6, 7; same-pair RAW.
- DP: Cell freeze T+1..T+6 and 13-cycle latency; `celledp` one per cycle at 9.
- Unhinted taken branch 18-cycle penalty, from flush plus refill stages.
- Hint: free, stall and ignored windows at their boundaries; replacement; loop persistence.
- `sync`, `dsync`, self-modifying code with and without `sync`, channel retry window.
- LS stages, sub-array counts, DMA over loads over fetch, one grant per cycle, ILB starvation and
  its removal by `hbrp`.
- `step_insn` and `step_cycle` give identical state and identical register, memory, FPSCR and
  instruction traces on a looping kernel (both profiles) and 40 random 600-instruction programs.

Review fixes: `wrch` waits for older loads and stores to reach the array (a DMA could overtake
them); a host stop request on a clocked SPU completes after the pipeline drains; clearing
single-step in flight no longer hangs; lowering `SPU_LSLR` while running no longer livelocks.

All reference tables were regenerated from the pinned sources and are byte-identical.

### Timing rules worth knowing

- Every result is written 8 cycles after issue on Cell (10 on `celledp`), so commit is in program
  order; DP-stall instructions are later but the freeze keeps the order.
- The 18-cycle mispredict and the 15-cycle (11 + 4) hint distance both come from the 15-cycle fetch.
- Stale code runs until `sync`: the ILB holds copies.
- Reading the decrementer, channel counts and DMA races differ between modes by design.

### Assumed behaviour

- `wrch` is held (`Sync` stall) until older loads and stores reach the LS array stage.
- `SPU_RunCntl` stop leaves `SPU_Status[R]` set, and `SPU_NPC` unwritable, until the drain ends.
- Branches resolve at age 4; wrong-path instructions are not issued (they take no LS cycles).
- Loads sample and stores write at the 4th LS stage; DMA data moves in the cycle it wins the port.
- A channel retry costs the same as a mispredict (20 cycles from first access to reissue).
- A fetch returns 128 bytes from the target aligned down to 64.
- FPSCR is not forwarded: `fscrrd` waits for its writers, DP instructions wait for `fscrwr`.
- A `fscrrd`-like DP stall instruction does not dual-issue.
- A hint at an address that holds no branch does nothing.

### Limits

- No `spu_timing` or hardware comparison; the cycle model is checked against documents only.
- DMA can take the LS every cycle (hardware: 1 in 8) until Phase 6; DMA starvation is overstated.
- A DMA or PPE access to another SPE's Local Store alias takes no port cycle there.
- Not modeled: pipelined hint mode, the hint fetch's three-idle-DMA-cycle rule, the 19-cycle
  mispredict variant, the 3-cycle minimum instruction runout, ECC activity, the early-silicon
  `hbr` bug.
- `step_insn` is refused while instructions are in flight.

## Phase 6

Delivered: the 4-ring EIB and the MIC (`src/timing/eib.cpp`, `mic.cpp`), replacing the Phase 4
instant transport. 1-8 SPEs, their MFCs and the interconnect run from `Machine::step_cycle()`; there
are no host threads. Timed PPE traffic (`ppe_put`, `ppe_get`). `CycleSnapshot` holds every packet
and arbiter. New events: `EibCommand`, `EibGrant`, `EibDeny`, `EibHop`, `EibDelivered`, `MicQueued`,
`MicGrant`, `MicWait`, `MicDone`, `SnoopInvalidate`.

Tests: 267, all passing on macOS arm64 (RelWithDebInfo and ASan+UBSan). Not built on Linux or
x86-64.

Nine Phase 4/5 tests relied on data moving in the step that sent it; they now wait for completion,
with the same behavioural assertions.

### Verified

- Ring positions against `eib_ring.tsv`; shortest-way routing for all SPE pairs; overlap, 3-flow
  and start-interval rules replayed from the grant events.
- 80 cycles at one hop, +2 per hop; one command per ring cycle.
- DMA takes the LS 1 cycle in 16 one way, 1 in 8 both ways, at the full rate, while straight-line
  code never starves for instructions.
- MIC: 8 SPEs and the PPE saturate, never above, one slot per 16 cycles.
- Contended `getllar`/`putllc` counter exact for 1-8 SPEs, with `Lr` from cross-SPE snoops.
- Two 8-SPE runs give identical event streams and snapshots; an unobserved run the same snapshot
  and cycle count.

### Assumed behaviour

- 62 command and snoop stages; one command grant per ring cycle, round-robin.
- Data arbitration: MIC first, then longest waiting. A transfer holds its segments until its last
  beat arrives. Short transfers take a full 8-beat packet and a full MIC slot.
- 16 requests in flight per MFC and for the PPE; 2 send buffers per SPE.
- Sends are read ahead of arrivals; arrived data waits for a slot that does not delay a read.
- Atomics take effect at the end of the command stages. `getllar` from memory pays the full DRAM
  latency; an atomic store takes a MIC slot but no DRAM stages.
- Multisource sync waits for the transfers into the SPE already on the bus.
- A transfer to the SPE's own alias takes a ring slot with zero hops.

### Limits

- Nothing compared with hardware; no measured bandwidth or latency curves were reproduced.
- Not modeled: the SPU's atomic cache and the PPE's caches (so lock-line latency is pessimistic),
  FlexIO/IOIF traffic and its bandwidth, XDR banks, refresh and read/write turnaround, resource
  allocation tokens, MFC classes, TLB.
- `read_storage`, `write_storage` and MMIO still act at once, outside the bus.

## Phase 7

Delivered: `spu_trace` (JSONL and instruction traces, `TimingCollector` report), the `spu_cli` cycle
debugger, the umbrella header `spu/spu.hpp` (CMake target `spu::spu`), `spu_kernels`, and four
microbenchmarks run from ELF images on `step_cycle()`. No change to `spu_core` or `spu_timing`.

Tests: 282, all passing on macOS arm64 (RelWithDebInfo and ASan+UBSan). Not built on Linux or
x86-64.

### Verified

- Double-buffered DMA tile: exact dot product and output array; dual issue; every get after the
  first pair is in flight while compute runs.
- Hinted against unhinted loop (100 iterations): 1 against 19 cycles from branch to target;
  18 x 99 against 18 mispredict cycles; total difference 18 x 98.
- `dfma` loop: identical results on both profiles, equal to host binary64 `fma`; issue interval 7
  against 1.
- 4 SPEs on one lock line: count of 100, `Lr` from snoops, identical event streams on replay.
- Report categories add up to the total; tracing on or off gives the same cycle count.

### Report definitions

- Total cycles: those in which the SPU issued, stalled or drained.
- Dual-issue rate: dual-issue cycles over issue cycles.
- Refill cycles after a flush are charged to what caused the flush, not to ILB starvation.
- A pipe or alignment conflict only ever costs the second slot, so it is listed under single issue.

### Limits

- The instruction trace has not been compared with RPCS3; the line format is ours.
- No binary trace format (an earlier design item).
- The test programs come from `tests/support/assembler.hpp`, not an SPU compiler.
- The CLI cannot write main storage out to a file after a run.

## Web frontend (`web/`)

Trace viewer over JSONL schema 1. 8 Vitest tests: the six demo traces load, a straight replay equals
checkpointed seeking, and the viewer's timing collector equals `--timing-report`. No C++ changed.
See README for what the trace cannot show.
