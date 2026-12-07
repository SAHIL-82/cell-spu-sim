#!/usr/bin/env python3
"""Write the hand-transcribed reference tables. Sources: ../PROVENANCE.md.
Usage: python3 -I make_tables.py OUT_DIR
"""
import sys
from pathlib import Path

out = Path(sys.argv[1])


def write(name, header, rows):
    with open(out / name, "w") as f:
        f.write("\t".join(header) + "\n")
        f.writelines("\t".join(map(str, r)) + "\n" for r in rows)


# ISA v1.2 section 9.3 (MSB-0, inclusive ranges)
write("fpscr.tsv", ["first_bit", "last_bit", "field", "slice"], [
    (0, 19, "unused", "-"), (20, 21, "RN0", 0), (22, 23, "RN1", 1), (24, 28, "unused", "-"),
    (29, 31, "SP_OVF_UNF_DIFF", 0), (32, 49, "unused", "-"),
    (50, 55, "DP_OVF_UNF_INX_INV_NAN_DENORM", 0), (56, 60, "unused", "-"),
    (61, 63, "SP_OVF_UNF_DIFF", 1), (64, 81, "unused", "-"),
    (82, 87, "DP_OVF_UNF_INX_INV_NAN_DENORM", 1), (88, 92, "unused", "-"),
    (93, 95, "SP_OVF_UNF_DIFF", 2), (96, 115, "unused", "-"),
    (116, 119, "SP_DBZ_slices_0_to_3", "-"), (120, 124, "unused", "-"),
    (125, 127, "SP_OVF_UNF_DIFF", 3)])

# Programming Handbook table 17-2
ch = """0 SPU_RdEventStat R 1 yes|1 SPU_WrEventMask W 1 no|2 SPU_WrEventAck W 1 no
3 SPU_RdSigNotify1 R 1 yes|4 SPU_RdSigNotify2 R 1 yes|5 reserved - 0 -|6 reserved - 0 -
7 SPU_WrDec W 1 no|8 SPU_RdDec R 1 no|9 MFC_WrMSSyncReq W 1 yes|10 reserved - 0 -
11 SPU_RdEventMask R 1 no|12 MFC_RdTagMask R 1 no|13 SPU_RdMachStat R 1 no|14 SPU_WrSRR0 W 1 no
15 SPU_RdSRR0 R 1 no|16 MFC_LSA W 1 no|17 MFC_EAH W 1 no|18 MFC_EAL W 1 no|19 MFC_Size W 1 no
20 MFC_TagID W 1 no|21 MFC_Cmd W 16 yes|22 MFC_WrTagMask W 1 no|23 MFC_WrTagUpdate W 1 yes
24 MFC_RdTagStat R 1 yes|25 MFC_RdListStallStat R 1 yes|26 MFC_WrListStallAck W 1 no
27 MFC_RdAtomicStat R 1 yes|28 SPU_WrOutMbox W 1 yes|29 SPU_RdInMbox R 4 yes
30 SPU_WrOutIntrMbox W 1 yes"""
write("channels.tsv", ["number", "mnemonic", "access", "max_entries", "blocking"],
      [row.split() for row in ch.replace("\n", "|").split("|")])

# Handbook table 18-2; masks cross-checked with RPCS3 MFC.h
ev = [(19, "Ms"), (20, "A"), (21, "Lr"), (22, "S1"), (23, "S2"), (24, "Le"),
      (25, "Me"), (26, "Tm"), (27, "Mb"), (28, "Qv"), (30, "Sn"), (31, "Tg")]
write("events.tsv", ["bit", "mask", "symbol"],
      [(b, f"0x{1 << (31 - b):08x}", s) for b, s in ev])

# CBEA table 8-1 (problem) and privileged-2 map; cross-checked with Linux asm/spu.h
p = [(0x00000, "MFC_MSSync", "RW"), (0x03004, "MFC_LSA", "W"), (0x03008, "MFC_EAH", "W"),
     (0x0300C, "MFC_EAL", "W"), (0x03010, "MFC_Size_Tag", "W"),
     (0x03014, "MFC_ClassID_Cmd_CMDStatus", "RW"), (0x03104, "MFC_QStatus", "R"),
     (0x03204, "Prxy_QueryType", "RW"), (0x0321C, "Prxy_QueryMask", "RW"),
     (0x0322C, "Prxy_TagStatus", "R"), (0x04004, "SPU_Out_Mbox", "R"),
     (0x0400C, "SPU_In_Mbox", "W"), (0x04014, "SPU_Mbox_Stat", "R"),
     (0x0401C, "SPU_RunCntl", "RW"), (0x04024, "SPU_Status", "R"), (0x04034, "SPU_NPC", "RW"),
     (0x1400C, "SPU_Sig_Notify_1", "RW"), (0x1C00C, "SPU_Sig_Notify_2", "RW")]
v = [(0x04000, "SPU_Out_Intr_Mbox", "R"), (0x04040, "SPU_PrivCntl", "RW"),
     (0x04058, "SPU_LSLR", "RW"), (0x04060, "SPU_ChnlIndex", "RW"),
     (0x04068, "SPU_ChnlCnt", "RW"), (0x04070, "SPU_ChnlData", "RW"), (0x04078, "SPU_Cfg", "RW")]
write("mmio.tsv", ["area", "offset", "name", "access"],
      [(a, f"0x{o:05x}", n, rw) for a, regs in (("problem", p), ("priv2", v)) for o, n, rw in regs])

# Linux asm/spu.h
write("spu_status.tsv", ["mask", "name"], [
    ("0x001", "running"), ("0x002", "stopped_by_stop"), ("0x004", "stopped_by_halt"),
    ("0x008", "waiting_for_channel"), ("0x010", "single_step"), ("0x020", "invalid_instruction"),
    ("0x040", "invalid_channel"), ("0x080", "isolated"), ("0x200", "isolated_load_status"),
    ("0x400", "isolated_exit_status")])

# CBEA command tables; cross-checked with RPCS3 MFC.h
cmd = """put 20 putb 21 putf 22 putl 24 putlb 25 putlf 26 puts 28 putbs 29 putfs 2a
putr 30 putrb 31 putrf 32 putrl 34 putrlb 35 putrlf 36
get 40 getb 41 getf 42 getl 44 getlb 45 getlf 46 gets 48 getbs 49 getfs 4a
sndsig a0 sndsigb a1 sndsigf a2 putlluc b0 putllc b4 putqlluc b8
barrier c0 mfceieio c8 mfcsync cc getllar d0""".split()
write("mfc_commands.tsv", ["mnemonic", "opcode"],
      [(cmd[i], "0x" + cmd[i + 1]) for i in range(0, len(cmd), 2)])

# Handbook figure 1-1: unit ID is the position around the ring
ring = ["IOIF0", "SPE6", "SPE4", "SPE2", "SPE0", "MIC", "PPE", "SPE1", "SPE3", "SPE5",
        "SPE7", "IOIF1"]
write("eib_ring.tsv", ["unit_id", "element"], list(enumerate(ring)))
