# cell-spu-sim — Bit-Exact, Cycle-Level Cell/B.E. & PowerXCell 8i SPU Simulator

[![CI](https://github.com/SAHIL-82/cell-spu-sim/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/SAHIL-82/cell-spu-sim/actions/workflows/ci.yml)

Simulates 1–8 SPEs of the Cell/B.E. (`--profile=cell`) or PowerXCell 8i (`--profile=celledp`):
all 199 SPU instructions with integer-only floating point, channels, the MFC, and a cycle model of
dual issue, branch hints, the Local Store pipeline, the EIB and the memory controller. Every
in-flight operation is a record in a named or numbered stage; every stall, bypass and arbitration
is an event.

**Not verified against hardware.** See [Verification status](#verification-status) before relying
on any number it prints.

## Architecture

| Library | Holds | Depends on |
|---|---|---|
| `spu_core` | state, decoder, instruction semantics, soft-float, channels, MFC | — |
| `spu_timing` | `Machine` and its one clock, issue, front end, Local Store, EIB, MIC | `spu_core` |
| `spu_trace` | JSONL and RPCS3-style traces, timing report | `spu_timing` |
| `spu_cli` | the cycle debugger | `spu_trace` |

Design and trace schema: [`ARCHITECTURE.md`](ARCHITECTURE.md). Status and limits:
[`PROGRESS.md`](PROGRESS.md). Sources of every table:
[`references/PROVENANCE.md`](references/PROVENANCE.md).

## Build (macOS)

Needs the Xcode command line tools and CMake 3.24 or newer. The first configure downloads
GoogleTest. `-j 2` keeps a laptop cool.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build -j 2
ctest --test-dir build -j 2 --output-on-failure

cmake -S . -B build-asan -DSPU_SANITIZE=ON      # ASan + UBSan
cmake --build build-asan -j 2
ctest --test-dir build-asan -j 2 --output-on-failure
```

## Command line

`spu_kernels` writes the microbenchmark programs, so there is something to run without an SPU
toolchain, and input vectors for `dot.elf`. Main storage starts zeroed; `--load-mem` fills it from
raw files.

```sh
mkdir -p /tmp/k && ./build/tests/spu_kernels /tmp/k
./build/src/cli/spu_cli --elf=/tmp/k/loop_hinted.elf --timing-report
./build/src/cli/spu_cli --elf=/tmp/k/dp.elf --profile=celledp --timing-report
./build/src/cli/spu_cli --elf=/tmp/k/counter.elf --spes=4 --trace-jsonl=/tmp/k/run.jsonl
./build/src/cli/spu_cli --elf=/tmp/k/dot.elf --interactive
```

`dot.elf` multiplies two vectors of 8,192 big-endian floats read from `0x10000` and `0x20000`,
writes the products to `0x30000`, and leaves the dot product in every word of `r10`:

```sh
printf 'run\ninspect-regs r10\nquit\n' | ./build/src/cli/spu_cli --elf=/tmp/k/dot.elf \
  --load-mem=0x10000:/tmp/k/dot_a.bin --load-mem=0x20000:/tmp/k/dot_b.bin \
  --interactive --timing-report
```

| Flag | Meaning |
|---|---|
| `--elf=<path>` | load into every SPE and start it |
| `--elf=<n>:<path>` | load into SPE `n` (overrides the plain form) |
| `--load-mem=<hex_ea>:<file>` | copy a file into main storage before the run; repeatable, in order |
| `--profile=cell\|celledp` | default `cell` |
| `--spes=1..8` | default 1 |
| `--dram-latency=<cycles>` | 500–1000, default 500 |
| `--max-cycles=<N>` | default 100,000,000; exit code 2 when reached |
| `--interactive` | debugger commands from standard input |
| `--trace-jsonl=<path>` | every event |
| `--trace-rpcs3=<path>` | one line per instruction; `<path>.speN` with several SPEs |
| `--timing-report` | summary at the end |

A run ends when every SPE has stopped and no DMA is outstanding.

### Debugger

| Command | Shows or does |
|---|---|
| `step-cycle [N]`, `sc` | advance the clock |
| `step-insn [N] [spe]`, `si` | clock until `spe` retires `N` more (may pass by one: dual issue) |
| `run [N]`, `break [pc]`, `delete <pc>`, `quit` | execution control; a breakpoint stops when `pc` issues |
| `inspect-pipe [spe]` | both pipes with stages, scoreboard, bypasses, this cycle's issue and stalls |
| `inspect-ls [spe]` | SRAM pipeline, arbiter winner and losers, sub-arrays, ILB, branch target buffer, hint |
| `inspect-mfc [spe]` | DMA queues, tags, channel counts, mailboxes, events, decrementer, reservation |
| `inspect-eib` | the four rings, packets, ramps, MIC queue and bandwidth |
| `inspect-regs [spe] [rN \| rN..rM]` | PC, SRR0, status, FPSCR, registers |
| `disasm [spe] [addr] [count]` | Local Store as instructions |

```
(spu) inspect-pipe
SPE 0 pipelines after cycle 39, issue-pc 0x00064
 even pipe
  seq 21 0x00054  ila $35,5  | stage 4 of 9, 5 to register-file write
  seq 22 0x00058  il $36,2  | stage 3 of 9, 6 to register-file write
 odd pipe
  seq 23 0x0005c  wrch $ch22,$35  | stage 2 of 9, 7 to register-file write
  ...
 cycle 39 activity
  bypass r36 to port 3 from seq 22 stage 3
  issued odd  0x00060  wrch $ch23,$36
  stall pipe_conflict at 0x00064
```

## Traces

JSONL: a header, then one object per event. Fields after `flags` are named per event kind.

```
{"schema":"spu-trace","version":1,"profile":"cell","spes":4}
{"c":682,"spe":1,"comp":"eib","kind":"snoop_invalidate","seq":0,"pc":"0x0","insn":"0x0","flags":0,"line_ea":"0x2000","writer":0,"write_ea":"0x2000","bytes":128}
```

Instruction trace (`PC word mnemonic [rNNN=value]`):

```
00000 42080003 ila r003=00001000000010000000100000001000
00008 40806805 il r005=000000d0000000d0000000d0000000d0
```

The instruction trace is meant for diffing against RPCS3's static interpreter, but the line format
is ours: RPCS3 has to be patched or scripted to print the same lines, and no such comparison has
been made.

## Timing report

```
SPU timing report (profile cell; modeled, not measured on hardware)

SPE 0
  total cycles          359
  retired instructions  635
  CPI                   0.565
  IPC                   1.769
  dual-issue rate       99.7% of issue cycles
  ...
  cycle breakdown
    dual issue                                 317   88.3%
    branch mispredict                           18    5.0%
```

The breakdown rows add up to the total. A mispredict, channel retry or `sync` is charged its flush
cycles and the instruction refill that follows. "ILB starvation" is only an empty buffer with no
flush to blame.

## Web frontend

`web/` is a trace viewer (React, TypeScript, Vite, Tailwind, hand-drawn SVG). It runs no simulation:
every frame is rebuilt from the events in a `--trace-jsonl` file.

Needs Node 22 or newer, besides the build requirements above.

```sh
cd web
npm install
npm run dev       # the first run builds spu_cli and generates the demo traces
```

| Command | Does |
|---|---|
| `npm run traces` | regenerate the demo traces in `web/public/traces/` (not committed) |
| `npm run build` | type-check and build to `web/dist/` (includes whatever traces exist) |
| `npm test` | check the viewer against the demo traces and the CLI's timing reports |

The demos are `dot_cell`, `hbrr_unhinted`, `hbrr_hinted`, `dfma_cell`, `dfma_celledp` and
`lockline_4spe`. To view your own run, drop its `.jsonl` or `.jsonl.gz` on the page. Add a `.dis`
file (output of the debugger's `disasm`) to see operands; without it only mnemonics are shown.

Views: one SPE's die, the 8-SPE chip with its four EIB rings, and a side-by-side timing report.
Arrow keys step a cycle and space plays.

Limits:

- The drawings are logical schematics, not physical floorplans.
- The trace has no Local Store image, ILB contents, channel counts or PPE-side mailbox contents.
  ILB line addresses are inferred from fetch events, and the rest is not shown.
- A trace is held in memory; the viewer refuses one longer than 5,000,000 cycles.

## Library

Link `spu::spu` and include one header:

```cpp
#include <spu/spu.hpp>

auto machine = spu::Machine::create({}).value();
spu::TimingCollector timing;
machine.add_observer(timing);
if (machine.load_elf(0, image) != spu::ElfError::Ok) return;
machine.start(0);
while (machine.spe(0).status & spu::status::kRunning) machine.step_cycle();
std::cout << spu::format_timing_report(timing, 1, machine.profile());
```

## Verification status

- Instruction encodings, pipes and latencies are cross-checked between binutils, RPCS3, the ISA and
  the Programming Handbook.
- Semantics and soft-float are tested against the documents and independent exact models.
- Cycle behaviour is tested against hand-computed counts from documented rules.
- **Nothing has been compared with Cell hardware, IBM's `spu_timing`, or an RPCS3 run.** Parts of
  the model are marked `assumed`, notably the 62 EIB command stages, MFC internal timing and the
  missing atomic cache.
- CI builds and tests on Linux x86-64 (GCC 13, Clang) and macOS arm64 (Apple Clang).

## License

[MIT](LICENSE)
