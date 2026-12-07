// What one SPE did in cycle T, sorted out of that cycle's events.
import { decode } from './trace/isa'
import type { Ev } from './trace/types'

export interface Slot {
  seq: number
  pc: number
  word: number
  pipe: number
  stage: number
  latency: number
}

export function frame(events: Ev[], spe: number) {
  const own = events.filter((e) => e.spe === spe)
  const of = (kind: string) => own.filter((e) => e.kind === kind)
  const reads = new Set<number>()
  const bypasses = of('bypass')
  for (const e of of('reg_read')) reads.add(e.reg!)
  for (const e of bypasses) reads.add(e.reg!)
  return {
    events: own,
    issues: of('issue'),
    stalls: of('stall'),
    flushes: of('flush'),
    slots: of('stage_enter').map((e): Slot => ({
      seq: e.seq, pc: Number(e.pc), word: Number(e.insn), pipe: e.pipe!, stage: e.stage!, latency: e.latency!,
    })),
    lsStages: of('ls_stage'),
    grants: of('ls_grant'),
    denies: of('ls_deny'),
    reads,
    writes: new Set(of('reg_write').map((e) => e.flags)),
    bypasses,
  }
}

export type Frame = ReturnType<typeof frame>

export type Listing = Map<number, { word: number; text: string }>

export const insnText = (listing: Listing, pc: number, word: number): string => {
  if (word === 0 && !listing.has(pc)) return ''
  const line = listing.get(pc)
  if (line?.text && line.word === word) return line.text
  return decode(word)?.mnemonic ?? `.word ${word.toString(16).padStart(8, '0')}`
}
