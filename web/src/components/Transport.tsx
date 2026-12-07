import { useEffect, useMemo, useState } from 'react'
import { MARK_DMA, MARK_MISPREDICT, MARK_STALL, type Replay } from '../trace/model'

const BUCKETS = 1000
const SPEEDS = [1, 5, 20, 100]

export default function Transport({ replay, spe, cycle, setCycle }: {
  replay: Replay; spe: number; cycle: number; setCycle: (c: number | ((c: number) => number)) => void
}) {
  const last = replay.trace.cycles - 1
  const [playing, setPlaying] = useState(false)
  const [speed, setSpeed] = useState(20)
  const [target, setTarget] = useState('')
  const clamp = (c: number) => Math.min(last, Math.max(0, c))

  // Playback only chooses which recorded cycle to show.
  useEffect(() => {
    if (!playing) return
    let frame = 0
    let before = performance.now()
    let owed = 0
    const tick = (now: number) => {
      owed += ((now - before) / 1000) * speed
      before = now
      const n = Math.floor(owed)
      if (n > 0) {
        owed -= n
        setCycle((c) => Math.min(last, c + n))
      }
      frame = requestAnimationFrame(tick)
    }
    frame = requestAnimationFrame(tick)
    return () => cancelAnimationFrame(frame)
  }, [playing, speed, last, setCycle])
  useEffect(() => { if (cycle >= last) setPlaying(false) }, [cycle, last])
  useEffect(() => setPlaying(false), [replay])

  useEffect(() => {
    const key = (e: KeyboardEvent) => {
      if (e.target instanceof HTMLInputElement || e.target instanceof HTMLSelectElement) return
      if (e.key === 'ArrowRight') setCycle((c) => Math.min(last, c + 1))
      else if (e.key === 'ArrowLeft') setCycle((c) => Math.max(0, c - 1))
      else if (e.key === ' ' && !(e.target instanceof HTMLButtonElement)) setPlaying((p) => !p)
      else return
      e.preventDefault()
    }
    window.addEventListener('keydown', key)
    return () => window.removeEventListener('keydown', key)
  }, [last, setCycle])

  const ticks = useMemo(() => {
    const marks = replay.marks[spe]
    const out = [new Set<number>(), new Set<number>()]
    // Stalls are shaded by the share of each bucket's cycles that lost issue.
    const stalls = new Array<number>(BUCKETS).fill(0)
    for (let c = 0; c < marks.length; c++) {
      if (!marks[c]) continue
      const x = Math.floor((c / marks.length) * BUCKETS)
      if (marks[c] & MARK_STALL) stalls[x]++
      if (marks[c] & MARK_MISPREDICT) out[0].add(x)
      if (marks[c] & MARK_DMA) out[1].add(x)
    }
    const perBucket = Math.max(1, marks.length / BUCKETS)
    const width = Math.max(1, BUCKETS / marks.length)
    return { stalls: stalls.map((n) => Math.min(1, n / perBucket)), width, mispredicts: [...out[0]], dma: [...out[1]] }
  }, [replay, spe])

  return (
    <footer className="border-t border-ink px-4 py-2 font-mono text-xs">
      <svg viewBox={`0 0 ${BUCKETS} 24`} preserveAspectRatio="none" className="w-full h-6 cursor-pointer"
        onClick={(e) => {
          const box = e.currentTarget.getBoundingClientRect()
          setCycle(clamp(Math.floor(((e.clientX - box.left) / box.width) * (last + 1))))
        }}>
        {ticks.stalls.map((share, x) => share > 0 && <rect key={x} x={x} y={8 * (1 - share)} width={ticks.width} height={8 * share} fill="#DC2626" fillOpacity={0.6} />)}
        {ticks.mispredicts.map((x) => <rect key={x} x={x} y={0} width={Math.max(2, ticks.width / 2)} height={16} fill="#DC2626" />)}
        {ticks.dma.map((x) => <rect key={x} x={x} y={16} width={ticks.width} height={8} fill="#D97706" />)}
        <rect x={(cycle / (last + 1)) * BUCKETS} y={0} width={2} height={24} fill="#0F3D5E" />
      </svg>
      <input type="range" min={0} max={last} value={cycle} aria-label="cycle" className="w-full accent-ink"
        onChange={(e) => setCycle(Number(e.target.value))} />
      <div className="flex flex-wrap items-center gap-2">
        <button className="btn" onClick={() => setCycle(clamp(cycle - 1))}>Step −1 Cycle</button>
        <button className="btn" onClick={() => setCycle(clamp(cycle + 1))}>Step +1 Cycle</button>
        <button className="btn" onClick={() => setCycle(replay.nextRetire(cycle, spe))}>Step +1 Insn</button>
        <button className={`btn w-20 ${playing ? 'btn-on' : ''}`} onClick={() => {
          if (!playing && cycle >= last) setCycle(0)
          setPlaying(!playing)
        }}>{playing ? 'Pause' : 'Play'}</button>
        {SPEEDS.map((s) => <button key={s} className={`btn ${s === speed ? 'btn-on' : ''}`} onClick={() => setSpeed(s)}>{s}</button>)}
        <span className="text-slate-500">cyc/s</span>
        <form className="flex gap-1 ml-2" onSubmit={(e) => {
          e.preventDefault()
          if (target.trim() !== '' && Number.isFinite(Number(target))) setCycle(clamp(Math.floor(Number(target))))
        }}>
          <input className="border border-hair px-2 w-24" placeholder="cycle" value={target} onChange={(e) => setTarget(e.target.value)} />
          <button className="btn">Jump to Cycle</button>
        </form>
        <span className="ml-auto text-ink font-bold">cycle {cycle} / {last}</span>
        <span className="text-slate-500">
          <span className="text-stall">▮</span> stall / mispredict (tall) <span className="text-dma">▮</span> DMA · SPE {spe}
        </span>
      </div>
    </footer>
  )
}
