import { useCallback, useEffect, useMemo, useRef, useState } from 'react'
import Inspector from './components/Inspector'
import Transport from './components/Transport'
import { type Listing, frame } from './frame'
import { parseDisassembly } from './trace/isa'
import { Replay } from './trace/model'
import { readTrace } from './trace/parse'
import { type SpeReport, collectReport, parseReport } from './trace/report'
import DieView from './views/DieView'
import EibView from './views/EibView'
import TimingView from './views/TimingView'

export interface Demo {
  id: string
  title: string
  trace: string
  report: string
  dis: string
}

interface Loaded {
  id: string
  title: string
  replay: Replay
  /** Disassembly per SPE. */
  listings: Listing[]
  reports: SpeReport[]
  source: string
}

type View = 'die' | 'eib' | 'timing'
const VIEWS: [View, string][] = [['die', 'SPE Silicon Die'], ['eib', '8-SPE + EIB Interconnect'], ['timing', 'Timing & Diff Report']]

/** Without a .dis file, list the instructions the trace saw issue. */
function listingsFor(replay: Replay, dis: Listing | null): Listing[] {
  const out: Listing[] = Array.from({ length: replay.trace.header.spes }, () => new Map(dis ?? []))
  if (!dis)
    for (const e of replay.trace.events) {
      if (e.kind !== 'issue' || e.spe === null) continue
      const word = Number(e.insn)
      out[e.spe]?.set(Number(e.pc), { word, text: '' })
    }
  return out
}

async function get(path: string): Promise<Response> {
  const r = await fetch(path)
  if (!r.ok) throw new Error(`${path}: HTTP ${r.status}`)
  return r
}

// #trace=<id>&view=<die|eib|timing>&cycle=<n>&spe=<n> opens a given frame.
const hash = new URLSearchParams(location.hash.slice(1))

export default function App() {
  const [demos, setDemos] = useState<Demo[]>([])
  const [data, setData] = useState<Loaded | null>(null)
  const [busy, setBusy] = useState<string | null>(null)
  const [error, setError] = useState<string | null>(null)
  const [view, setView] = useState<View>((hash.get('view') as View) || 'die')
  const [spe, setSpe] = useState(Number(hash.get('spe') ?? 0))
  const [cycle, setCycle] = useState(0)
  const [selected, setSelected] = useState<string | null>(hash.get('block'))
  const request = useRef(0)
  const first = useRef(true)

  const load = useCallback(async (name: string, work: () => Promise<Loaded>) => {
    const mine = ++request.current
    setBusy(name)
    setError(null)
    try {
      const next = await work()
      if (mine !== request.current) return
      const start = first.current ? hash.get('cycle') : null
      const issued = next.replay.trace.events.find((e) => e.kind === 'issue')
      setData(next)
      setCycle(Math.min(next.replay.trace.cycles - 1, Math.max(0, Number(start ?? issued?.c ?? 0))))
      setSpe((s) => (s < next.replay.trace.header.spes ? s : 0))
      first.current = false
    } catch (e) {
      if (mine === request.current) setError(`${name}: ${(e as Error).message}`)
    } finally {
      if (mine === request.current) setBusy(null)
    }
  }, [])

  const loadDemo = useCallback((d: Demo) => load(d.title, async () => {
    const replay = new Replay(await readTrace(await (await get(`traces/${d.trace}`)).blob()))
    const dis = parseDisassembly(await (await get(`traces/${d.dis}`)).text())
    const reports = parseReport(await (await get(`traces/${d.report}`)).text())
    return { id: d.id, title: d.title, replay, listings: listingsFor(replay, dis), reports, source: 'the CLI report' }
  }), [load])

  const loadFiles = useCallback((files: File[]) => {
    const trace = files.find((f) => /\.jsonl(\.gz)?$/.test(f.name))
    if (!trace) return setError('Drop a .jsonl or .jsonl.gz trace (a .dis listing may accompany it).')
    load(trace.name, async () => {
      const replay = new Replay(await readTrace(trace, (n) => setBusy(`${trace.name} (${(n / 1e6) | 0} MB)`)))
      const dis = files.find((f) => f.name.endsWith('.dis'))
      return {
        id: `file:${trace.name}`, title: trace.name, replay,
        listings: listingsFor(replay, dis ? parseDisassembly(await dis.text()) : null),
        reports: collectReport(replay.trace), source: 'computed from the trace',
      }
    })
  }, [load])

  useEffect(() => {
    get('traces/index.json').then((r) => r.json()).then((list: Demo[]) => {
      setDemos(list)
      const d = list.find((x) => x.id === hash.get('trace')) ?? list[0]
      if (d) loadDemo(d)
    }).catch(() => setError('No bundled traces. Run `npm run traces`, or drop a .jsonl file here.'))
  }, [loadDemo])

  const state = useMemo(() => data?.replay.stateAt(cycle), [data, cycle])
  const events = useMemo(() => data?.replay.eventsAt(cycle) ?? [], [data, cycle])
  const spes = data?.replay.trace.header.spes ?? 1
  const profile = data?.replay.trace.header.profile ?? 'cell'
  // State and trace change together; guard the one render where spe is stale.
  const current = Math.min(spe, spes - 1)
  const f = useMemo(() => frame(events, current), [events, current])

  return (
    <div className="h-full flex flex-col"
      onDragOver={(e) => e.preventDefault()}
      onDrop={(e) => { e.preventDefault(); loadFiles([...e.dataTransfer.files]) }}>
      <nav className="flex flex-wrap items-center gap-3 border-b border-ink px-4 py-2 font-mono text-xs">
        <span className="font-bold tracking-[0.2em] text-ink text-sm">CELL SPE SIMULATOR</span>
        <span className="flex">
          {VIEWS.map(([v, label]) => <button key={v} className={`btn ${v === view ? 'btn-on' : ''}`} onClick={() => setView(v)}>{label}</button>)}
        </span>
        <span className="flex" title="Set by the loaded trace">
          {(['cell', 'celledp'] as const).map((p) => (
            <span key={p} className={`border px-2 py-0.5 ${data && profile === p ? 'border-ink text-ink font-bold' : 'border-hair text-slate-400'}`}>
              {p === 'cell' ? 'Cell/B.E. 90nm' : 'PowerXCell 8i 65nm'}
            </span>
          ))}
        </span>
        {view === 'die' && spes > 1 && (
          <select className="btn" value={current} onChange={(e) => setSpe(Number(e.target.value))} aria-label="SPE">
            {Array.from({ length: spes }, (_, i) => <option key={i} value={i}>SPE {i}</option>)}
          </select>
        )}
        <span className="ml-auto flex items-center gap-2">
          {busy && <span className="text-dma">loading {busy}…</span>}
          <select className="btn" aria-label="kernel" value={data?.id ?? ''}
            onChange={(e) => { const d = demos.find((x) => x.id === e.target.value); if (d) loadDemo(d) }}>
            {data?.id.startsWith('file:') && <option value={data.id}>{data.title}</option>}
            {demos.map((d) => <option key={d.id} value={d.id}>{d.title}</option>)}
          </select>
          <label className="btn">
            Load trace…
            <input type="file" multiple accept=".jsonl,.gz,.dis" className="hidden"
              onChange={(e) => { loadFiles([...(e.target.files ?? [])]); e.target.value = '' }} />
          </label>
        </span>
      </nav>
      {error && <div className="border-b border-stall text-stall font-mono text-xs px-4 py-1">{error}</div>}

      <main className="flex-1 min-h-0">
        {view === 'timing' ? (
          <TimingView demos={demos} current={data} />
        ) : !data || !state ? (
          <div className="p-6 font-mono text-sm text-slate-500">{busy ? 'Loading trace…' : 'Drop a .jsonl trace anywhere.'}</div>
        ) : view === 'eib' ? (
          <EibView state={state} events={events} cycle={cycle} spes={spes} jump={setCycle}
            openSpe={(n) => { setSpe(n); setView('die') }} />
        ) : (
          <div className="flex h-full min-h-0">
            <div className="flex-1 min-w-0 overflow-hidden">
              <DieView spe={current} profile={profile} cycle={cycle} state={state.spes[current]} f={f}
                listing={data.listings[current]} selected={selected} select={setSelected} />
            </div>
            {selected && (
              <Inspector id={selected} state={state.spes[current]} f={f} listing={data.listings[current]}
                cycle={cycle} close={() => setSelected(null)} />
            )}
          </div>
        )}
      </main>
      {data && view !== 'timing' && <Transport replay={data.replay} spe={current} cycle={cycle} setCycle={setCycle} />}
    </div>
  )
}
