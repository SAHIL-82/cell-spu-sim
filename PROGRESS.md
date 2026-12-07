# Progress

| Phase | State |
|---|---|
| 0 Scaffold and references | **done** (2026-12-07) |
| 1 State, vectors, Local Store, ELF, event stream | not started |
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

### Open decision (before Phase 5)

PowerXCell 8i timing of `dfma`, `fesd`, `frds`, `fscrrd`: the handbook table says 13 cycles with a
6-cycle stall; its text and GCC say double precision is fully pipelined.

Spec differences found are listed in `references/PROVENANCE.md`.
