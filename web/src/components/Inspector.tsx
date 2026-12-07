import { useState } from 'react'
import { type Frame, type Listing, insnText } from '../frame'
import { channelName, mfcName, unitBlock } from '../trace/isa'
import type { SpeState } from '../trace/model'
import { type Ev, hex } from '../trace/types'

const words = (v: string | undefined) => (v ?? '0'.repeat(32)).match(/.{8}/g)!.join(' ')

const COMPONENTS: Record<string, string[]> = {
  ls: ['ls', 'fetch'], arbiter: ['ls'], ilb: ['ilb', 'hbr', 'fetch', 'branch'], issue: ['issue', 'branch'],
  gpr: ['regfile', 'forward'], dma: ['mfc', 'eib', 'mic'], proxy: ['mfc', 'mmio'],
  channels: ['channel', 'event', 'dec', 'mmio'], ato: ['mfc', 'eib'], iso: ['iso'],
}

const Section = ({ title, children }: { title: string; children: React.ReactNode }) => (
  <section className="border-t border-hair px-3 py-2">
    <h3 className="text-[10px] font-bold tracking-widest text-ink mb-1">{title}</h3>
    {children}
  </section>
)

const eventText = (e: Ev) => {
  const { c: _c, spe: _s, comp, kind, seq, pc, insn: _i, flags, ...args } = e
  return `${comp}.${kind} seq=${seq} pc=${pc}${flags ? ` flags=${flags}` : ''} ${Object.entries(args).map(([k, v]) => `${k}=${v}`).join(' ')}`
}

export default function Inspector({ id, state, f, listing, cycle, close }: {
  id: string; state: SpeState; f: Frame; listing: Listing; cycle: number; close: () => void
}) {
  const [all, setAll] = useState(false)
  const unit = id.startsWith('unit:') ? id.slice(5) : null
  const slots = f.slots.filter((s) => !unit || unitBlock(s.word) === unit)
  const events = all ? f.events : f.events.filter((e) =>
    unit ? unitBlock(Number(e.insn)) === unit && Number(e.insn) !== 0 : (COMPONENTS[id] ?? []).includes(e.comp))
  const regs = id === 'gpr'
    ? Array.from({ length: 128 }, (_, r) => r)
    : [...new Set([...f.reads, ...f.writes])].sort((a, b) => a - b)
  const base = Math.max(0, (state.pc & ~3) - 24)

  return (
    <aside className="w-[390px] shrink-0 border-l border-ink overflow-y-auto font-mono text-[11px]">
      <header className="flex justify-between items-center px-3 py-2">
        <span className="font-bold text-ink">{id.replace('unit:', '').toUpperCase()} · cycle {cycle}</span>
        <button className="btn" onClick={close}>close</button>
      </header>

      <Section title={`IN FLIGHT${unit ? ` IN ${unit}` : ''} (${slots.length})`}>
        {slots.length === 0 && <div className="text-slate-400">none</div>}
        {slots.map((s) => (
          <div key={s.seq} className={s.pipe === 0 ? 'text-even' : 'text-odd'}>
            #{s.seq} {hex(s.pc)} {insnText(listing, s.pc, s.word)}
            <span className="text-slate-500"> · stage {s.stage}, latency {s.latency}</span>
          </div>
        ))}
      </Section>

      {(id === 'dma' || id === 'proxy') && (
        <Section title="QUEUE">
          {state.dma.filter((d) => d.proxy === (id === 'proxy')).map((d) => (
            <div key={d.id}>#{d.id} {mfcName.get(d.opcode)} tag {d.tag} EA {d.ea} LSA {hex(d.lsa)} {d.size}B · {d.phase} (since {d.since})</div>
          ))}
        </Section>
      )}
      {id === 'channels' && (
        <Section title="LAST ACCESS PER CHANNEL">
          {Object.entries(state.channels).map(([ch, v]) => (
            <div key={ch}>{ch} {channelName.get(Number(ch))} {v.write ? '←' : '→'} {v.value} @ {v.cycle}</div>
          ))}
          <div className="text-slate-500 mt-1">Channel counts and PPE-side mailbox contents are not in the trace.</div>
        </Section>
      )}

      <Section title={id === 'gpr' ? 'REGISTERS (big-endian words)' : 'REGISTERS READ / WRITTEN THIS CYCLE'}>
        {regs.map((r) => (
          <div key={r} className={f.writes.has(r) ? 'text-ink font-bold' : f.reads.has(r) ? 'text-teal-ink' : ''}>
            r{String(r).padEnd(3, ' ')} {words(state.regs[r])} {f.writes.has(r) ? 'W' : ''}{f.reads.has(r) ? 'R' : ''}
          </div>
        ))}
      </Section>

      <Section title="LOCAL STORE AROUND PC">
        {Array.from({ length: 14 }, (_, i) => base + i * 4).map((pc) => {
          const line = listing.get(pc)
          return (
            <div key={pc} className={pc === state.pc ? 'bg-slate-100 font-bold' : ''}>
              {hex(pc)} {line ? `${line.word.toString(16).padStart(8, '0')}  ${insnText(listing, pc, line.word)}` : '········  (not in listing)'}
            </div>
          )
        })}
      </Section>

      <Section title={`CYCLE EVENTS (${events.length}/${f.events.length})`}>
        <label className="block mb-1"><input type="checkbox" checked={all} onChange={(e) => setAll(e.target.checked)} /> all of this SPE</label>
        {events.map((e, i) => (
          <div key={i} className={`break-all mb-0.5 ${e.kind === 'stall' || e.kind === 'ls_deny' || e.kind === 'eib_deny' ? 'text-stall' : ''}`}>{eventText(e)}</div>
        ))}
      </Section>
    </aside>
  )
}
