// The --timing-report model. parseReport() reads the CLI's own text;
// collectReport() applies TimingCollector's rules (src/trace/report.cpp) to a
// trace, for files that come without a report. tests/ holds the two together.
import type { Trace } from './parse'

export interface Row {
  name: string
  count: number
}

export interface SpeReport {
  spe: number
  cycles: number
  retired: number
  dualRate: number
  lsDeniedByDma: number
  breakdown: Row[]
  single: Row[]
}

const LOST = [
  'RAW hazard', 'pipe/alignment conflict', 'FPD issue freeze', 'branch mispredict', 'HBR stall',
  'LS DMA contention', 'LS busy (hbrp fetch)', 'channel block', '5-cycle channel retry',
  'ILB starvation', 'sync / ordering', 'start-up fetch', 'drain after stop',
]
const SINGLE = [
  'pipe conflict', 'alignment (odd word)', 'RAW hazard', 'FPD issue freeze', 'LS busy',
  'channel wait', 'ILB empty', 'HBR stall', 'sync / ordering', 'branch/stop/sync first',
]
const refill = (reason: string): string =>
  reason === 'mispredict' ? 'branch mispredict'
  : reason === 'channel_retry' ? '5-cycle channel retry'
  : reason === 'sync' ? 'sync / ordering' : 'start-up fetch'

const secondSlot: Record<string, string> = {
  pipe_conflict: 'pipe conflict', raw_hazard: 'RAW hazard', waw_hazard: 'RAW hazard',
  dp_freeze: 'FPD issue freeze', ls_busy: 'LS busy', channel_blocked: 'channel wait',
  channel_retry: 'channel wait', ilb_empty: 'ILB empty', hint_stall: 'HBR stall',
  sync: 'sync / ordering',
}

export function collectReport(trace: Trace): SpeReport[] {
  const n = trace.header.spes
  const t = Array.from({ length: n }, () => ({
    cycles: 0, retired: 0, dual: 0, single: 0, denied: 0,
    lost: new Map<string, number>(), why: new Map<string, number>(),
    refilling: null as string | null,
  }))
  const bump = (m: Map<string, number>, k: string) => m.set(k, (m.get(k) ?? 0) + 1)
  for (let c = 0; c < trace.cycles; c++) {
    const now = Array.from({ length: n }, () => ({
      active: false, issued: 0, firstPc: 0, stall: null as string | null, deniedByDma: false,
    }))
    for (let i = trace.start[c]; i < trace.start[c + 1]; i++) {
      const e = trace.events[i]
      if (e.spe === null || e.spe >= n) continue
      const s = now[e.spe]
      switch (e.kind) {
        case 'issue':
          s.active = true
          if (s.issued++ === 0) s.firstPc = Number(e.pc)
          t[e.spe].refilling = null
          break
        case 'stall': s.active = true; s.stall ??= e.reason!; break
        case 'stage_enter': s.active = true; break
        case 'flush': s.active = true; t[e.spe].refilling = e.reason!; break
        case 'insn_execute': t[e.spe].retired++; break
        case 'ls_deny':
          if (e.winner === 'dma') {
            t[e.spe].denied++
            if (e.loser === 'load' || e.loser === 'store') s.deniedByDma = true
          }
          break
      }
    }
    now.forEach((s, spe) => {
      if (!s.active) return
      const a = t[spe]
      a.cycles++
      if (s.issued >= 2) { a.dual++; return }
      if (s.issued === 1) {
        a.single++
        bump(a.why, s.stall ? (secondSlot[s.stall] ?? 'branch/stop/sync first')
          : s.firstPc & 4 ? 'alignment (odd word)' : 'branch/stop/sync first')
        return
      }
      let why = 'drain after stop'
      switch (s.stall) {
        case null: if (a.refilling) why = refill(a.refilling); break
        case 'raw_hazard': case 'waw_hazard': why = 'RAW hazard'; break
        case 'pipe_conflict': why = 'pipe/alignment conflict'; break
        case 'dp_freeze': why = 'FPD issue freeze'; break
        case 'ls_busy': why = s.deniedByDma ? 'LS DMA contention' : 'LS busy (hbrp fetch)'; break
        case 'channel_blocked': why = 'channel block'; break
        case 'ilb_empty': why = a.refilling ? refill(a.refilling) : 'ILB starvation'; break
        case 'hint_stall': why = 'HBR stall'; break
        case 'sync': why = 'sync / ordering'; break
        case 'branch_flush': why = 'branch mispredict'; break
        case 'channel_retry': why = '5-cycle channel retry'; break
      }
      bump(a.lost, why)
    })
  }
  return t.map((a, spe) => {
    const breakdown: Row[] = [
      { name: 'dual issue', count: a.dual },
      { name: 'single issue', count: a.single },
      ...LOST.filter((k) => k !== 'pipe/alignment conflict' || a.lost.has(k))
        .map((name) => ({ name, count: a.lost.get(name) ?? 0 })),
    ]
    const single: Row[] = [
      { name: 'pipe/alignment conflict', count: (a.why.get(SINGLE[0]) ?? 0) + (a.why.get(SINGLE[1]) ?? 0) },
      ...SINGLE.slice(2).filter((k) => a.why.has(k)).map((name) => ({ name, count: a.why.get(name)! })),
    ]
    const issue = a.dual + a.single
    return {
      spe, cycles: a.cycles, retired: a.retired, dualRate: issue ? Math.floor((1000 * a.dual + Math.floor(issue / 2)) / issue) / 10 : 0,
      lsDeniedByDma: a.denied, breakdown, single,
    }
  }).filter((r) => r.cycles > 0)
}

export function parseReport(text: string): SpeReport[] {
  const out: SpeReport[] = []
  let current: SpeReport | null = null
  let section: Row[] | null = null
  for (const line of text.split('\n')) {
    let m: RegExpExecArray | null
    if ((m = /^SPE (\d+)$/.exec(line))) {
      current = { spe: Number(m[1]), cycles: 0, retired: 0, dualRate: 0, lsDeniedByDma: 0, breakdown: [], single: [] }
      out.push(current)
      section = null
    } else if (!current) continue
    else if ((m = /total cycles\s+(\d+)/.exec(line))) current.cycles = Number(m[1])
    else if ((m = /retired instructions\s+(\d+)/.exec(line))) current.retired = Number(m[1])
    else if ((m = /dual-issue rate\s+([\d.]+)%/.exec(line))) current.dualRate = Number(m[1])
    else if ((m = /LS grants lost to DMA\s+(\d+)/.exec(line))) current.lsDeniedByDma = Number(m[1])
    else if (line.startsWith('  cycle breakdown')) section = current.breakdown
    else if (line.startsWith('  why single issue')) section = current.single
    else if (section && (m = /^ {4}(.+?)\s+(\d+)\s+[\d.]+%$/.exec(line)))
      section.push({ name: m[1], count: Number(m[2]) })
  }
  return out.filter((r) => r.cycles > 0)
}
