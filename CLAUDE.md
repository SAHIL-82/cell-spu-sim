# cell-spu-sim

Bit-exact, cycle-accurate, fully observable simulator of the Cell/B.E. SPE (`--profile=cell`) and
PowerXCell 8i (`--profile=celledp`), 1–8 SPEs. It is the execution, timing and verification backend
for a future SPU toolchain.

- Primary spec: `docs/Cell SPU Architecture and Simulation.pdf` (text has OCR artifacts).
- Design, trace schema, roadmap: `ARCHITECTURE.md`. Status: `PROGRESS.md`.
- Verified external tables: `references/` (each with provenance).

Without poppler, extract the PDF text on macOS with a short Swift PDFKit script.

## Architecture invariants

Do not break these without the user's agreement.

1. **No fake delays.** No sleeps, wall-clock timers, or "compute, then count down". Every in-flight
   operation is a record that occupies a named stage and moves only when the clock steps. Where
   hardware latency is known but its internal stages are not, use numbered stages and label the
   record `assumed`; do not invent stage names.
2. **Everything is observable.** Each stall, bypass, arbitration winner and loser, state change and
   memory beat emits a `CycleEvent`. New state must appear in `CycleSnapshot` in the same change.
3. **Observation never changes behaviour.** Results and cycle counts are identical with tracing on
   or off.
4. **Layering.** `spu_core` never includes timing, trace-export or CLI headers. `spu_timing` calls
   core semantics and never reimplements them. One implementation of each instruction.
5. **Determinism.** One central clock. No host threads for SPEs, MFC or EIB. No unordered-container
   iteration order, pointer values, randomness or host time in anything that affects state.
6. **No host floating point** (`float`, `double`, `<cmath>`) in `spu_core` or `spu_timing`.
7. **One instruction table.** Decoder, disassembler, test encoder, scoreboard and pipe routing are
   all derived from it.
8. **Provenance.** Every architectural or timing constant is tagged `spec` (PDF), `ref`
   (`references/`) or `assumed` (our model). Never present `assumed` as hardware fact.

## Finalized decisions

Do not reopen these without the user's agreement.

- **Instruction set:** 199 opcodes in `opcodes.tsv`; aliases in `aliases.tsv` (the 5 names that
  make up the spec's 204, plus `lr`); modifier forms in `modifier_forms.tsv`.
- **Estimates:** `frest`/`frsqest` use RPCS3's 32/64-entry fraction tables.
- **Double precision:** as the SPE hardware, on both profiles: denormal operands are zeros of the
  same sign, every NaN result is the default NaN, denormal results are IEEE. (`ref` for Cell/B.E.,
  `assumed` for PowerXCell 8i.)
- **Channel retry (Phase 5):** a second access to the same channel within 5 cycles is retried with
  a pipeline flush.
- **PowerXCell 8i `dfma`:** 9 cycles, 0 issue stall (corrects handbook Table B-1).
- **PowerXCell 8i `fesd`, `frds`:** 9 cycles, 0 issue stall (GCC `spu.md` `celledp` reservation;
  corrects handbook Table B-1; approved by the user). **`fscrrd`:** 13 cycles, 6 stall, as printed (GCC has no pattern).
- **Illegal channel accesses** (reserved 5, 6, 10, >30, or wrong direction): read 0, writes
  dropped, warning event, as retail hardware. No halt.

## SPU conventions

- Big-endian, MSB-0: bit 0 is the MSB; byte 0 of a register is the most significant.
- Preferred slots: word 0, halfword 1, byte 3.
- Access registers and Local Store only through `Vec128` / `LocalStore` accessors. No type-punning
  casts, no `__attribute__((packed))` overlays, no signed overflow, no out-of-range shifts.

## Coding conventions

- C++20, CMake ≥ 3.24, Clang. Must build on macOS arm64 and Linux x86-64. No VMs, no codegen step
  that needs another language.
- `-Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror`.
- Namespace `spu`. Types `PascalCase`, functions and variables `snake_case`, constants `kName`,
  files `snake_case.{hpp,cpp}`.
- Fixed-width integers for architectural values. No exceptions or heap allocation in the per-cycle
  path. Guest faults are state (`SPU_Status`), not C++ exceptions.
- Public headers in `include/spu/`; everything else stays in `src/`.
- Tests: GoogleTest. Expected values come from the spec or `references/`, never from running the
  code under test.

## Build and test

Local Mac rules, to keep CPU thermals low:

- Always cap build and test jobs at 2 (`-j 2`). Never use a bare `-j`.
- Iterate on arm64 RelWithDebInfo only. Run arm64 ASan+UBSan once, right before committing a phase.
- Do not build x86-64 under Rosetta locally. (A GitHub Actions x86-64 job may be added later.)

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build -j 2
ctest --test-dir build -j 2 --output-on-failure

cmake -S . -B build-asan -DSPU_SANITIZE=ON      # ASan + UBSan
cmake --build build-asan -j 2
ctest --test-dir build-asan -j 2 --output-on-failure
```

The first configure downloads GoogleTest (pinned by hash). The sanitizer tests take under a minute.

## Git rules

- Never commit a broken build or a failing test. Run `ctest -j 2 --output-on-failure` before every commit.
- Conventional commits: `feat(decoder): ...`, `fix(softfloat): ...`, `test(mfc): ...`.
- At the end of each phase: update `PROGRESS.md` (test counts, verified specs, known edge cases),
  commit, and push to `origin main`.
- No build outputs, downloaded third-party source trees or secrets in the repo.
