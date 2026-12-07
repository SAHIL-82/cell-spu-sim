// Mnemonics, units and latencies come from the simulator's own tables.
import channelsTsv from '../../../references/channels.tsv?raw'
import ringTsv from '../../../references/eib_ring.tsv?raw'
import mfcTsv from '../../../references/mfc_commands.tsv?raw'
import opcodesTsv from '../../../references/opcodes.tsv?raw'
import type { Profile } from './types'

const rows = (tsv: string): string[][] =>
  tsv.trim().split('\n').slice(1).map((l) => l.split('\t'))

export interface Insn {
  mnemonic: string
  pipe: number
  unit: string
  cellStall: number
  edpStall: number
}

const byWidth = new Map<number, Map<number, Insn>>()
for (const r of rows(opcodesTsv)) {
  const width = Number(r[2])
  let table = byWidth.get(width)
  if (!table) byWidth.set(width, (table = new Map()))
  table.set(Number(r[3]), {
    mnemonic: r[0],
    pipe: Number(r[5]),
    unit: r[6],
    cellStall: Number(r[8]) || 0,
    edpStall: Number(r[10]) || 0,
  })
}
const widths = [...byWidth.keys()].sort((a, b) => a - b)

export function decode(word: number): Insn | null {
  for (const w of widths) {
    const found = byWidth.get(w)!.get(word >>> (32 - w))
    if (found) return found
  }
  return null
}

export const freezeCycles = (i: Insn, profile: Profile): number =>
  profile === 'cell' ? i.cellStall : i.edpStall

export type UnitBlock = 'FXU' | 'FP6' | 'FP7' | 'FPD' | 'SHUF' | 'EST' | 'LSU' | 'BR' | 'CH' | 'NOP'

export function unitBlock(word: number): UnitBlock {
  const i = decode(word)
  if (!i) return 'NOP'
  if (i.mnemonic === 'frest' || i.mnemonic === 'frsqest') return 'EST'
  switch (i.unit) {
    case 'FX2': case 'FX3': case 'FXB': return 'FXU'
    case 'FP6': case 'FP7': case 'FPD': return i.unit
    case 'SHUF': return 'SHUF'
    case 'LS': return 'LSU'
    case 'BR': return 'BR'
    case 'SPR': return 'CH'
    default: return 'NOP'
  }
}

export const channelName = new Map(rows(channelsTsv).map((r) => [Number(r[0]), r[1]]))
export const mfcName = new Map(rows(mfcTsv).map((r) => [Number(r[1]), r[0]]))
/** Element names by ring position (eib_ring.tsv). */
export const ringElements: string[] = rows(ringTsv).map((r) => r[1])
export const speElement = (spe: number): number => ringElements.indexOf(`SPE${spe}`)

/** `spu_cli disasm` lines, keyed by address. */
export function parseDisassembly(text: string): Map<number, { word: number; text: string }> {
  const out = new Map<number, { word: number; text: string }>()
  for (const line of text.split('\n')) {
    const m = /0x([0-9a-f]+)\s+([0-9a-f]{8})\s+(.*)$/.exec(line)
    if (m) out.set(parseInt(m[1], 16), { word: parseInt(m[2], 16), text: m[3].trim() })
  }
  return out
}
