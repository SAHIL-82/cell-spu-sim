# Reference table provenance

Retrieved 2026-12-07. No third-party file is stored in this repository; the tables hold names and
numbers only. binutils and GCC are GPLv3, RPCS3 and Linux are GPLv2.

## Sources

| Id | Source | Revision / SHA-256 (first 16) |
|---|---|---|
| BU | binutils `include/opcode/spu-insns.h`, <https://gnu.googlesource.com/binutils-gdb> | head `cdf65c83b377`, file `6c2441bf9bf51a10` |
| RP | RPCS3 `rpcs3/Emu/Cell/{SPUOpcodes.h,SPUThread.cpp,MFC.h}`, <https://github.com/RPCS3/rpcs3> | `22cd02d67cdb`; `d0e5ebf90617152d`, `dfb3c4e502888d1f` |
| LX | Linux `arch/powerpc/include/asm/spu.h`, <https://github.com/torvalds/linux> | `292ac9b693fa`, file `335b7c185b145fa0` |
| ISA | SPU ISA v1.2 (27 Jan 2007), <https://arcm.csc.ncsu.edu/~mueller/cluster/ps3/SDK3.0/docs/arch/SPU_ISA_v1.2_27Jan2007_pub.pdf> | `e699698426796c3e` |
| CBEA | CBEA v1.02 (11 Oct 2007), <https://www.cresco.enea.it/LA1/cresco_sp14_ylichron/CBE-docs/CBEA_v1.02_11Oct2007_pub.pdf> | `01650b0822955b83` |
| PH | Cell BE / PowerXCell 8i Programming Handbook v1.11, <https://www.cresco.enea.it/LA1/cresco_sp14_ylichron/CBE-docs/CellBE_PXCell_Handbook_v1.11_12May08_pub.pdf> | `1c766d3a75fb75bb` |
| RP2 | RPCS3 `rpcs3/Emu/Cell/SPUInterpreter.cpp` (`stopd` signal 0x3FFF; RRR field cross-check) | `22cd02d67cdb`; `dc90cefd6d6101cb` |
| BU2 | binutils `opcodes/spu-dis.c` (disassembly syntax) | `cdf65c83b377`; `277b8618061fa0d5` |
| EL | binutils `include/elf/{common.h,spu.h}` (`EM_SPU` = 23, `PF_OVERLAY` = 1 << 27) | files `50604a5f380e8deb`, `3d19c59de572eac2` |
| FPU | Mueller et al., "The Vector Floating-Point Unit in a Synergistic Processor Element of a CELL Processor", ARITH-17 (2005), <https://www.acsel-lab.com/arithmetic/arith17/papers/ARITH17_Mueller.pdf> | `8b30c2b0ec1e5a8f` |
| LX2 | Linux `arch/powerpc/platforms/cell/spufs/hw_ops.c` (`SPU_RUNCNTL_ISOLATE` use) | `292ac9b693fa`; `53f74ce210b7333e` |
| GCC | GCC `gcc/config/spu/spu.md`, branch `releases/gcc-9` (the SPU port was removed in GCC 10), <https://github.com/gcc-mirror/gcc> | file `172ce602aac4f3e0` |

CBEA chapters 7, 8, 9, 11, 16 and PH 5, 6.2, 17, 19 were the source for Phase 4 behaviour.

The `revision` of BU is the repository head at retrieval time; the file hash identifies the content.

## Tables

| File | Sources | Check |
|---|---|---|
| `opcodes.tsv` | BU, checked against RP, ISA, PH B-1; GCC for `fesd`/`frds` | 199/199 agree on format width and opcode (BU, RP, ISA) and pipe (BU, PH); three decided timing corrections (`dfma`, `fesd`, `frds`, below) |
| `modifier_forms.tsv`, `aliases.tsv` | BU, PH | flag bits sit at instruction bits `flag_bits << 14` |
| `fpscr.tsv` | ISA 9.3 | covers bits 0..127 exactly (tested) |
| `frest_*_lut.tsv`, `frsqest_*_lut.tsv` | **RP only** | exponent tables match the required exponent; full-mantissa sweeps meet the ISA 1 ulp bound |
| `channels.tsv` | PH 17-2, CBEA 9-2 | |
| `events.tsv` | PH 18-2, RP | |
| `mmio.tsv` | CBEA 8-1 and privileged maps, LX | `SPU_Out_Intr_Mbox` is privileged-2 |
| `spu_status.tsv` | LX | |
| `mfc_commands.tsv` | CBEA, RP | all values agree |
| `eib_ring.tsv` | PH figure 1-1 | |

Regenerate with `tools/extract.py SOURCES_DIR references` and `tools/make_tables.py references`.
Text was extracted from the PDFs with macOS PDFKit. `opcodes.tsv` columns: `opcode` is right-aligned
in `opcode_bits`; `opcode11` is left-aligned to 11 bits (the decoder index of its first slot);
`unit` is BU's class (it says FX2 for the five eDP-only DP compares: use the latency columns);
`deps` is BU's operand-dependency digits.

RRR register fields (ISA): `RT` = bits 4:10, `RB` = 11:17, `RA` = 18:24, `RC` = 25:31.
BU names the 4:10 field `C` and the 25:31 field `T`.

## Where the sources differ from `docs/Cell SPU Architecture and Simulation.pdf`

1. **Instruction count.** ISA, RP and PH list 199 instructions, not 204. 204 is BU's distinct names
   without `lr`; it includes `syscall`, `biht`, `bihf`, `bit`, `bif`, which reuse other opcodes.
2. **Estimate LUTs.** ISA v1.2 p.215 prints no constants. The only source found is RP: 32 (`frest`)
   and 64 (`frsqest`) fraction entries plus 256-entry exponent tables, not "128 entries".
   (ps3recomp carries a copy of RP's tables, so it is not independent.)
3. **FPSCR.** Every range the PDF left open is simply unused in ISA 9.3.
4. **PowerXCell 8i double precision.** PH Table B-1 lists `dfma`, `fesd`, `frds`, `fscrrd` as 13
   cycles with a 6-cycle stall on PowerXCell 8i, while other DP arithmetic is 9/0. PH Table B-6 and
   its text show DP at 9 cycles, "fully pipelined and dual-issued". Decided (2026-12-07):
   - `dfma` is **9 cycles, 0 stall**, a correction of the B-1 row. It is the one place
     `opcodes.tsv` differs from PH as printed (`tools/extract.py` applies it). Basis: B-6 and its
     text, and the 12.8 GFLOPS/SPE peak (two DP fused multiply-adds per cycle at 3.2 GHz), which a
     6-cycle stall cannot reach.
   - `fesd`, `frds`, `fscrrd` were held at 13/6 pending a cross-check against GCC, done in Phase 5
     (retrieved 2026-12-07). GCC `spu.md` has two DP reservations: `FPD` (`tune` `cell`: both pipes,
     latency 7, its comment saying the 6-cycle stall is deliberately ignored) and `FPD_CELLEDP`
     (latency 9, "dual-issuable, fully pipelined", `pipe0 + fp`). `extendsfdf2` (`fesd`) and
     `truncdfsf2` (`frds`) have `type` `fpd`, so on `celledp` they get the 9-cycle pipelined
     reservation, with no exception. **`fesd` and `frds` are now 9/0** (`tools/extract.py` applies
     it).
   - **`fscrrd` stays 13/6**: GCC has no instruction pattern for it (only the unused
     `UNSPEC_FSCRRD` constant), so it gives no evidence either way.
   - GCC is a compiler's scheduling model, not a hardware measurement.
5. **Channel retry (not in the PDF).** PH B-1 note 4: a second `rdch`/`wrch`/`rchcnt` to the same
   channel (or among the event status/mask/ack channels) within 5 cycles is retried with a flush.
   Decided: modeled in Phase 5 as a 5-cycle retry plus pipeline flush.
6. **Double precision.** The PDF describes full IEEE NaN and denormal support. FPU section 3.2:
   the SPE's DP unit treats denormal operands as zero (denormal results are IEEE) and never
   propagates a NaN operand; it produces a generic NaN. ISA 9.2 allows both. Decided (2026-12-07):
   follow FPU on both profiles. The paper describes Cell/B.E.; for PowerXCell 8i it is assumed.
7. **`1/0`.** The PDF says reciprocal estimation of zero gives `0x7FFFFFFF`. In ISA p. 215 that is
   the result of the `frest`, `fi`, Newton-Raphson sequence, not of `frest`, whose result is the
   base-and-step word from the table.

## Channel, MFC and isolation differences (Phase 4)

8. **Reserved channels.** ISA, CBEA and the PDF: `rdch`/`wrch` stop the SPU. PH 17.1.3: Cell/B.E.
   and PowerXCell 8i do not (reads give 0, writes are dropped). Decided in Phase 5: follow PH, for
   reserved channels (5, 6, 10, above 30) and for valid channels used in the wrong direction, with a
   warning event. `SPU_Status` invalid-channel is therefore never set by the SPE's channels.
9. **`SPU_RunCntl`.** CBEA 8.5.1: `10` is isolation *exit*, `11` isolation *load*. The PDF calls 2
   "Isolate". Linux's `SPU_RUNCNTL_ISOLATE` = 2 is a bit it ORs with RUNNABLE (LX2). CBEA is
   implemented.
10. **Isolated pause.** CBEA figure 11-1 lets `00` stop an isolated SPU. The PDF disables
    supervisory pause. We follow the PDF; `10` is therefore accepted while running.
11. **Failed isolated load.** The PDF says it recovers out of isolation; CBEA has a Load Failed
    state that stays isolated until an exit request. CBEA is implemented.
12. **`MFC_RdTagMask` count.** The PDF's table reads "Always 0"; CBEA 9.3.4 says `rchcnt` gives 1.
13. **List 4 GB boundary.** The PDF says buffers cannot cross it; CBEA 7.4 says element start
    addresses share `EAH` but a transfer may cross.
14. **`Lr` on a second `getllar`.** CBEA 7.8.1 says it "can cause" the event; 9.12.10 and the
    status description say local actions never do. No event is raised.
15. **Alignment errors** raise a PPE interrupt. There is no SPU event bit for them.

## Latencies

Result latencies are in `opcodes.tsv` (PH B-1): simple fixed 2; word shift/rotate and byte ops 4;
SP float 6; `fi`, conversions, 16-bit multiply 7; shuffle, quadword shift, estimates, link branch 4;
load/store 6; channel/SPR 6; hint 15; Cell DP 13 with 6 stall. Pipeline stage letters and writeback
staging are in PH tables B-5/B-6; PH prints N/A for non-link branches and also for `brsl`/`brasl`,
so their link-register latency (4, as for `bisl`) is assumed; inline prefetch behaviour (15-cycle line fill) is in PH B.1.4.

## SPU timing (Phase 5)

16. **Hint separation.** The PDF and PH 24.3.3: free if the hint precedes the branch by 11 cycles
    plus 4 instruction pairs; ignored under 4 pairs plus 1 cycle. Modeled: the target takes 15
    cycles to fetch (PH B.1.4), so the branch is free if it reaches issue 15 or more cycles after
    the hint, stalls if sooner, and ignores the hint if fewer than 4 fetch groups separate them or
    it arrives within 4 cycles. PH also calls only hints 8..31 instructions ahead "stallable"; we
    stall any hint past the minimum. PH's pipelined hint mode and its "three idle DMA cycles" rule
    for hint fetches are not modeled.
17. **Mispredict penalty.** PDF 18 cycles; PH 24.3 "18 to 19, depending on the address of the
    branch target". Modeled: 18 (resolve at age 4, then a 15-cycle fetch).
18. **Hint latency.** PH B-1 gives 15; GCC's `HBR` reservation says 18. 15 is used, as the target
    fetch time.
19. **Local Store DMA rate.** PH 3.1.1.3: DMA uses the LS at most one cycle in eight. The Phase 4
    interconnect spaces DMA accesses 8 cycles apart, 16 in each direction.

## Interconnect (Phase 6)

20. **Hop latency.** The PDF gives "~80 cycles base + 1 cycle per additional hop" and also "1 EIB
    cycle per 2 SPU cycles" for hops. The cycle in the first is read as a ring cycle: each extra hop
    adds 2 SPU cycles.
21. **Ring direction names.** `eib_ring.tsv` gives the order only; that clockwise is ascending
    position is assumed. No result depends on the name.
