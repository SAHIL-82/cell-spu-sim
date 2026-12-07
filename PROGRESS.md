# Progress

| Phase | State |
|---|---|
| 0 Scaffold and references | **done** (2026-12-07) |
| 1 State, vectors, Local Store, ELF, event stream | **done** (2026-12-07) |
| 2 Decoder and integer semantics | not started |
| 3 Soft-float | not started |
| 4 Channels, MFC, isolation | not started |
| 5 SPU timing | not started |
| 6 Multi-SPE, EIB, MIC | not started |
| 7 CLI and end-to-end | not started |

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

## Phase 5 notes

- Cross-check `celledp` `fesd`, `frds`, `fscrrd` (13/6) against GCC `gcc/config/spu/spu.md`.
- Model the 5-cycle same-channel retry with pipeline flush.
