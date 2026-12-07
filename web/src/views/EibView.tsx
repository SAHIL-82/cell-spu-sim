// The chip: 12 elements in eib_ring.tsv order on four unidirectional rings.
// Rings 0 and 1 run clockwise (ascending position, assumed), 2 and 3 counter.
import { Block, C, Defs, T } from '../components/svg'
import { frame } from '../frame'
import { ringElements, speElement } from '../trace/isa'
import { MIC_WINDOW, type MachineState } from '../trace/model'
import type { Ev } from '../trace/types'

const RING_NAMES = ['CW0', 'CW1', 'CCW0', 'CCW1']
const elementX = (p: number) => 150 + (p >= 6 ? p - 6 : 5 - p) * 196
const top = (ring: number) => 250 + ring * 26
const bottom = (ring: number) => 530 - ring * 26
const point = (p: number, ring: number): [number, number] => [elementX(p), p >= 6 ? top(ring) : bottom(ring)]
const leftEdge = (ring: number) => 60 + ring * 14
const rightEdge = (ring: number) => 1220 - ring * 14

/** The ring wire from `source`, `hops` elements onward. */
function wire(source: number, hops: number, ring: number): string {
  const step = ring < 2 ? 1 : 11
  let p = source
  let d = `M ${point(p, ring).join(' ')}`
  for (let i = 0; i < hops; i++) {
    const next = (p + step) % 12
    if ((p === 11 && next === 0) || (p === 0 && next === 11)) d += ` H ${rightEdge(ring)} V ${point(next, ring)[1]}`
    if ((p === 5 && next === 6) || (p === 6 && next === 5)) d += ` H ${leftEdge(ring)} V ${point(next, ring)[1]}`
    d += ` L ${point(next, ring).join(' ')}`
    p = next
  }
  return d
}

export default function EibView({ state, events, cycle, spes, openSpe, jump }: {
  state: MachineState; events: Ev[]; cycle: number; spes: number
  openSpe: (n: number) => void; jump: (c: number) => void
}) {
  const packets = [...state.packets.values()]
  const flying = packets.filter((p) => p.stage === 'ring')
  const denies = events.filter((e) => e.kind === 'eib_deny')
  const snoops = events.filter((e) => e.kind === 'snoop_invalidate')
  const grants = state.micGrants.filter((c) => c > cycle - MIC_WINDOW).length
  // 128 bytes per grant at 3.2 GHz.
  const gbps = (grants * 128 * 3.2) / MIC_WINDOW

  const element = (p: number) => {
    const name = ringElements[p]
    const x = elementX(p) - 86
    const y = p >= 6 ? 70 : 566
    const spe = /^SPE(\d)$/.exec(name)
    const n = spe ? Number(spe[1]) : null
    const denied = denies.filter((e) => e.why !== 'command_bus' && (e.why === 'off_ramp' ? e.destination : e.source) === p)
    const live = n !== null && n < spes
    const f = live ? frame(events, n) : null
    const s = live ? state.spes[n] : null
    const lost = snoops.some((e) => e.spe === n)
    const stall = f && !f.issues.length ? f.stalls[0] : undefined
    return (
      <g key={name}>
        <path d={`M ${elementX(p)} ${p >= 6 ? 220 : 566} V ${p >= 6 ? top(3) : bottom(3)}`} stroke={C.hair} strokeWidth={6} />
        <g opacity={n !== null && !live ? 0.4 : 1}>
          <Block x={x} y={y} w={172} h={150} title={name} note={`pos ${p}`} alert={lost || denied.length > 0}
            onClick={live ? () => openSpe(n) : undefined}>
            {n !== null && !live && <T x={x + 86} y={y + 80} anchor="middle" color={C.mute}>not in this run</T>}
            {s && f && (
              <>
                {/* A miniature die: LS banks, the two pipes, the MFC. */}
                {[0, 1, 2, 3].map((b) => {
                  const busy = s.ls.some((a) => cycle - a.granted < 6 && a.first >> 5 === b)
                  return <rect key={b} x={x + 8 + b * 20} y={y + 24} width={18} height={30} fill={busy ? C.ink : C.wash} stroke="url(#blueprint)" strokeWidth={0.7} />
                })}
                <rect x={x + 92} y={y + 24} width={34} height={30} fill={f.slots.some((v) => v.pipe === 0) ? C.even : '#fff'} stroke="url(#blueprint)" />
                <rect x={x + 130} y={y + 24} width={34} height={30} fill={f.slots.some((v) => v.pipe === 1) ? C.odd : '#fff'} stroke="url(#blueprint)" />
                <T x={x + 8} y={y + 70}>PC 0x{s.pc.toString(16)} · ret {s.retired}</T>
                <T x={x + 8} y={y + 85} color={stall ? C.stall : C.text}>{f.issues.length ? `issue ×${f.issues.length}` : stall ? stall.reason : 'idle'}</T>
                <T x={x + 8} y={y + 100} color={s.dma.length ? C.dma : C.mute}>MFC {s.dma.length} command(s)</T>
                <T x={x + 8} y={y + 115} color={s.reservation ? C.dma : C.mute}>resv {s.reservation ?? '—'}</T>
              </>
            )}
            {name === 'MIC' && (
              <>
                <T x={x + 8} y={y + 40}>XDR memory controller</T>
                <T x={x + 8} y={y + 62} color={C.dma} bold>{gbps.toFixed(1)} / 25.6 GB/s</T>
                <rect x={x + 8} y={y + 70} width={156} height={12} fill="#fff" stroke={C.hair} />
                <rect x={x + 8} y={y + 70} width={(156 * Math.min(gbps, 25.6)) / 25.6} height={12} fill={C.dma} />
                <T x={x + 8} y={y + 96} size={9} color={C.mute}>last {MIC_WINDOW} cycles at 3.2 GHz</T>
                <T x={x + 8} y={y + 114}>queue {state.micDepth}</T>
                <T x={x + 8} y={y + 128}>in DRAM {packets.filter((v) => v.stage === 'dram').length}</T>
              </>
            )}
            {name === 'PPE' && <T x={x + 8} y={y + 40} color={C.mute}>Power core (traffic only)</T>}
            {name.startsWith('IOIF') && <T x={x + 8} y={y + 40} color={C.mute}>I/O interface (unused)</T>}
            <T x={x + 8} y={y + 142} size={9} color={C.stall} bold>
              {lost ? 'Lr: reservation lost ' : ''}{denied.length ? `throttled: ${[...new Set(denied.map((e) => e.why))].join(', ')}` : ''}
            </T>
          </Block>
        </g>
      </g>
    )
  }

  return (
    <div className="flex h-full min-h-0">
      <svg viewBox="0 0 1280 780" className="flex-1 min-w-0 h-full">
        <Defs />
        <rect x={6} y={6} width={1268} height={768} fill="none" stroke="url(#blueprint)" strokeWidth={2} />
        <rect x={11} y={11} width={1258} height={758} fill="none" stroke="url(#blueprint)" strokeWidth={0.6} />
        <rect x={24} y={22} width={190} height={30} fill="url(#blueprint)" />
        <T x={119} y={42} size={13} anchor="middle" color="#fff" bold>CELL B.E. · EIB</T>
        <T x={228} y={42} color={C.mute}>four 16-byte rings · 128-byte packets · cycle {cycle}</T>

        {[0, 1, 2, 3].map((ring) => (
          <g key={ring}>
            <rect x={leftEdge(ring)} y={top(ring)} width={rightEdge(ring) - leftEdge(ring)} height={bottom(ring) - top(ring)} fill="none" stroke="url(#blueprint)" strokeOpacity={0.45} />
            <T x={640} y={top(ring) - 4} size={9} anchor="middle" color={C.ink}>{RING_NAMES[ring]} {ring < 2 ? '▶' : '◀'}</T>
          </g>
        ))}
        {Array.from({ length: 12 }, (_, p) => element(p))}

        {flying.map((p) => {
          const at = (p.source + (p.ring < 2 ? p.done : 12 - p.done)) % 12
          const [hx, hy] = point(at, p.ring)
          return (
            <g key={p.id}>
              <path d={wire(p.source, p.hops, p.ring)} fill="none" stroke={C.dma} strokeOpacity={0.35} strokeWidth={3} />
              <path d={wire(p.source, p.done, p.ring)} fill="none" stroke={C.dma} strokeWidth={3} />
              <rect x={hx - 17} y={hy - 8} width={34} height={16} fill={C.dma} />
              <T x={hx} y={hy + 4} size={8} anchor="middle" color="#fff" bold>#{p.id}</T>
            </g>
          )
        })}
        {snoops.map((e, i) => {
          const from = e.writer! < 8 ? speElement(e.writer!) : ringElements.indexOf('PPE')
          const a = [elementX(from), from >= 6 ? 220 : 566]
          const p = speElement(e.spe!)
          const b = [elementX(p), p >= 6 ? 220 : 566]
          return <path key={i} d={`M ${a.join(' ')} Q 640 390 ${b.join(' ')}`} fill="none" stroke={C.stall} strokeWidth={2} strokeDasharray="6 4" />
        })}
      </svg>

      <aside className="w-72 shrink-0 border-l border-hair overflow-y-auto font-mono text-[11px] p-3">
        <h3 className="font-bold text-ink text-[10px] tracking-widest mb-1">PACKETS ({packets.length})</h3>
        {packets.map((p) => (
          <div key={p.id} className={p.stage === 'ring' ? 'text-dma' : ''}>
            #{p.id} {p.op} {p.ea} {p.bytes}B · {p.stage}
            {p.stage === 'ring' ? ` ${RING_NAMES[p.ring]} ${p.done}/${p.hops}` : ''}
            {p.deny && p.stage !== 'ring' ? <span className="text-stall"> ({p.deny})</span> : null}
          </div>
        ))}
        <h3 className="font-bold text-ink text-[10px] tracking-widest mt-3 mb-1">RECENT SNOOP INVALIDATIONS</h3>
        {state.snoops.length === 0 && <div className="text-slate-400">none yet</div>}
        {[...state.snoops].reverse().map((s, i) => (
          <button key={i} className="block text-left text-stall hover:underline cursor-pointer" onClick={() => jump(s.cycle)}>
            @{s.cycle}: SPE{s.writer} wrote {s.line} → SPE{s.victim} Lr
          </button>
        ))}
      </aside>
    </div>
  )
}
