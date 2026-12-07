#!/usr/bin/env bash
# Builds the simulator, runs the microbenchmark kernels and writes their traces,
# timing reports and disassembly to web/public/traces/ (not committed).
set -euo pipefail

root="$(cd "$(dirname "$0")/../.." && pwd)"
build="${SPU_BUILD_DIR:-$root/build}"
out="$root/web/public/traces"

[ -f "$build/CMakeCache.txt" ] || cmake -S "$root" -B "$build" -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build "$build" -j 2 --target spu_cli spu_kernels

work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
"$build/tests/spu_kernels" "$work"
mkdir -p "$out"
cli="$build/src/cli/spu_cli"
index=""

# name, title, ELF, instructions to disassemble, extra spu_cli flags...
run() {
  local name="$1" title="$2" elf="$work/$3" count="$4"
  shift 4
  "$cli" --elf="$elf" "$@" --trace-jsonl="$work/$name.jsonl" --timing-report >"$out/$name.report.txt"
  printf 'disasm 0 0 %s\nquit\n' "$count" |
    "$cli" --elf="$elf" "$@" --interactive | grep -E '0x[0-9a-f]{5}  [0-9a-f]{8}  ' >"$out/$name.dis"
  gzip -9 -n -c "$work/$name.jsonl" >"$out/$name.jsonl.gz"
  index="$index${index:+,}
  {\"id\":\"$name\",\"title\":\"$title\",\"trace\":\"$name.jsonl.gz\",\"report\":\"$name.report.txt\",\"dis\":\"$name.dis\"}"
  echo "  $name"
}

# Disassembly length: the code segment of each kernel, in words.
words() { echo $((($(wc -c <"$work/$1") - 84) / 4)); }

run dot_cell "Dot product, double-buffered DMA (cell)" dot.elf "$(words dot.elf)" \
  --load-mem=0x10000:"$work/dot_a.bin" --load-mem=0x20000:"$work/dot_b.bin"
run hbrr_unhinted "Counted loop, no branch hint" loop_unhinted.elf "$(words loop_unhinted.elf)"
run hbrr_hinted "Counted loop, hoisted hbrr" loop_hinted.elf "$(words loop_hinted.elf)"
run dfma_cell "dfma loop (Cell/B.E.)" dp.elf 160
run dfma_celledp "dfma loop (PowerXCell 8i)" dp.elf 160 --profile=celledp
run lockline_4spe "getllar/putllc counter, 4 SPEs" counter.elf "$(words counter.elf)" --spes=4

printf '[%s\n]\n' "$index" >"$out/index.json"
echo "wrote $out"
