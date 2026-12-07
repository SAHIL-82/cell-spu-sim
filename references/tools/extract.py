#!/usr/bin/env python3
"""Regenerate and cross-check references/*.tsv from locally downloaded sources.

Usage: python3 -I extract.py SOURCES_DIR OUT_DIR
SOURCES_DIR needs: spu-insns.h, SPUOpcodes.h, SPUThread.cpp, isa.txt, hb.txt
(isa.txt / hb.txt are plain-text extractions of the IBM PDFs; see ../PROVENANCE.md).
Only facts (names, numbers) are written; no source text is copied.
"""
import re
import sys
from pathlib import Path

src, out = Path(sys.argv[1]), Path(sys.argv[2])
WIDTH = {"RRR": 4, "RI18": 7, "LBT": 7, "RI10": 8, "RI16": 9, "RI8": 10,
         "RR": 11, "RI7": 11, "LBTI": 11}

# --- binutils: the base list ------------------------------------------------
entries, modifiers = [], []
rx = re.compile(r'^APUOP(FB)?\(\s*M_\w+\s*,\s*(\w+)\s*,\s*0x([0-9a-fA-F]+)\s*,\s*'
                r'(?:0x([0-9a-fA-F]+)\s*,\s*)?"(\w+)"\s*,\s*_A\d\([^)]*\)\s*,\s*(\d+)\s*,\s*(\w+)\)')
for line in (src / "spu-insns.h").read_text().splitlines():
    m = rx.match(line)
    if not line.startswith("APUOP"):
        continue
    if not m:
        sys.exit("unparsed binutils line: " + line)
    fb, fmt, op, bits, name, deps, unit = m.groups()
    e = dict(name=name, fmt=fmt, op11=int(op, 16), deps=deps, unit=unit)
    (modifiers if fb else entries).append(dict(e, bits=int(bits, 16)) if fb else e)

# One row per instruction. binutils repeats a row for optional operands, and
# lists extra assembler names that reuse another instruction's opcode.
ALIASES = {"lr": "ori", "syscall": "mtspr", "biht": "bihnz", "bihf": "bihz",
           "bit": "binz", "bif": "biz"}
base, aliases = {}, {}
for e in entries:
    (aliases if e["name"] in ALIASES else base).setdefault(e["name"], e)

# --- RPCS3 ------------------------------------------------------------------
rp = {}
for magn, val, name in re.findall(r'\{\s*(\d+),\s*0x([0-9a-f]+),\s*GET\((\w+)\)',
                                  (src / "SPUOpcodes.h").read_text()):
    rp[name.lower()] = (11 - int(magn), int(val, 16) << int(magn))

# --- ISA v1.2 encoding diagrams ----------------------------------------------
isa_lines = (src / "isa.txt").read_text().splitlines()
isa = {}
for i, line in enumerate(isa_lines[:-1]):
    m = re.match(r'^([a-z]+)(\s|$)', line)
    if not m or m.group(1) not in base:
        continue
    for nxt in isa_lines[i + 1:i + 3]:
        b = re.match(r'^([01](?: ?[01]){3,10})(?![0-9])', nxt)
        if b:
            bits = b.group(1).replace(" ", "")
            w = WIDTH[base[m.group(1)]["fmt"]]
            if len(bits) >= w:
                isa.setdefault(m.group(1), int(bits[:w], 2) << (11 - w))
            break

# --- Handbook Table B-1: pipeline, latency, stall per profile ----------------
hb = (src / "hb.txt").read_text()
start = hb.index("Table B-1. SPU Instructions (Sheet 1 of 8)")
table = hb[start:hb.index("B.1.3 Fetch and Issue Rules", start)]
table = re.sub(r'(?m)^\d\. .*$', '', table)               # footnote paragraphs
table = table.replace("62, 3, 4", "6").replace("N/A2, 4", "N/A")
table = re.sub(r'N/A 05\b', 'N/A 0', table)
num = r'(N/A|N/S|\d+)'
row = re.compile(rf'(?<![\w/])([01]) {num} {num} {num} {num}(?![\w/])')
names = sorted(set(base) | {m["name"] for m in modifiers} | {"iiretd"})
starts = sorted((m.start(), m.group(1)) for m in
                re.finditer(r'(?m)^(' + "|".join(names) + r')\b', table))
timing = {}
for k, (pos, name) in enumerate(starts):
    end = len(table)
    for pos2, _ in starts[k + 1:]:
        if row.search(table, pos, pos2):
            end = pos2
            break
    m = row.search(table, pos, end)
    if m:
        timing.setdefault(name, m.groups())

# --- cross-checks -------------------------------------------------------------
problems = []
for n, e in base.items():
    w = WIDTH[e["fmt"]]
    if n not in rp:
        problems.append(f"{n}: missing from RPCS3")
    elif rp[n] != (w, e["op11"]):
        problems.append(f"{n}: RPCS3 {rp[n]} != binutils {(w, e['op11'])}")
    if n not in isa:
        problems.append(f"{n}: no ISA encoding found")
    elif isa[n] != e["op11"]:
        problems.append(f"{n}: ISA {isa[n]:#x} != binutils {e['op11']:#x}")
    if n not in timing:
        problems.append(f"{n}: not in handbook Table B-1")
problems += [f"{n}: in RPCS3 only" for n in rp if n not in base]

ODD_UNITS = {"SHUF", "LS", "BR", "SPR", "LNOP"}
UNIT_LAT = {"FX2": "2", "FX3": "4", "FXB": "4", "FP6": "6", "FP7": "7", "SHUF": "4"}
for n, e in base.items():
    if n not in timing:
        continue
    pipe, lat = timing[n][0], timing[n][1]
    if (pipe == "1") != (e["unit"] in ODD_UNITS):
        problems.append(f"{n}: pipe {pipe} disagrees with binutils unit {e['unit']}")
    want = UNIT_LAT.get(e["unit"])
    if want and lat not in (want, "N/A", "N/S"):
        problems.append(f"{n}: handbook latency {lat}, binutils unit {e['unit']}")

# Decided correction (../PROVENANCE.md): Table B-1 prints 13/6 for dfma on
# PowerXCell 8i; Table B-6 and its text show pipelined 9-cycle double precision.
if timing.get("dfma", ("",) * 5)[3:] != ("13", "6"):
    sys.exit("dfma erratum: handbook row is not the expected 13/6")
timing["dfma"] = (*timing["dfma"][:3], "9", "0")
# Decided (../PROVENANCE.md): GCC spu.md schedules fesd and frds on celledp as
# 9-cycle, fully pipelined; Table B-1 prints 13/6.
for name in ("fesd", "frds"):
    if timing.get(name, ("",) * 5)[3:] != ("13", "6"):
        sys.exit(f"{name} erratum: handbook row is not the expected 13/6")
    timing[name] = (*timing[name][:3], "9", "0")

with open(out / "opcodes.tsv", "w") as f:
    f.write("mnemonic\tformat\topcode_bits\topcode\topcode11\tpipe\tunit\t"
            "cell_latency\tcell_stall\tedp_latency\tedp_stall\tdeps\n")
    for n, e in sorted(base.items(), key=lambda kv: kv[1]["op11"]):
        w = WIDTH[e["fmt"]]
        t = timing.get(n, ("?",) * 5)
        f.write("\t".join([n, e["fmt"], str(w), f"0x{e['op11'] >> (11 - w):03x}",
                           f"0x{e['op11']:03x}", t[0], e["unit"], *t[1:], e["deps"]]) + "\n")

with open(out / "aliases.tsv", "w") as f:
    f.write("alias\tcanonical\topcode11\n")
    for n, e in sorted(aliases.items()):
        f.write(f"{n}\t{ALIASES[n]}\t0x{e['op11']:03x}\n")

# Modifier forms: same opcode, extra bits (D/E interrupt, C sync, P prefetch).
seen = {}
for m in modifiers:
    seen.setdefault(m["name"], m)
parent = {e["op11"]: n for n, e in base.items()}
with open(out / "modifier_forms.tsv", "w") as f:
    f.write("mnemonic\tbase\tflag_bits\tin_handbook\n")
    for n, m in sorted(seen.items()):
        f.write(f"{n}\t{parent[m['op11']]}\t0x{m['bits']:02x}\t{'yes' if n in timing else 'no'}\n")

# --- estimate lookup tables (RPCS3) -------------------------------------------
cpp = (src / "SPUThread.cpp").read_text()
for tab, size in (("frest_fraction", 32), ("frest_exponent", 256),
                  ("frsqest_fraction", 64), ("frsqest_exponent", 256)):
    body = re.search(rf'spu_{tab}_lut\[{size}\]\s*=\s*\{{(.*?)\}};', cpp, re.S).group(1)
    vals = [int(v, 0) for v in re.findall(r'0x[0-9A-Fa-f]+|\b0\b', body)]
    if len(vals) > size:
        sys.exit(f"{tab}: {len(vals)} values for {size} slots")
    vals += [0] * (size - len(vals))      # C aggregate initialisation zero-fills
    with open(out / f"{tab}_lut.tsv", "w") as f:
        f.write("index\tvalue\n")
        f.writelines(f"{i}\t0x{v:08x}\n" for i, v in enumerate(vals))

print(f"binutils APUOP rows {len(entries)}, distinct instructions {len(base)}, aliases {len(aliases)}, "
      f"modifier forms {len(seen)}")
print(f"RPCS3 {len(rp)}, ISA encodings {len(isa)}, handbook rows matched "
      f"{sum(n in timing for n in base)}")
print("\n".join(problems) or "no cross-check differences")
