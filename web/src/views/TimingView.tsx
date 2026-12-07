import { useEffect, useState } from 'react'
import { type SpeReport, parseReport } from '../trace/report'
import type { Demo } from '../App'

const color = (name: string) =>
  name === 'dual issue' ? '#1D4ED8'
  : name === 'single issue' ? '#0F766E'
  : name.startsWith('LS') || name === 'channel block' ? '#D97706'
  : name === 'start-up fetch' || name === 'drain after stop' ? '#CBD5E1'
  : '#DC2626'

const pct = (n: number, total: number) => (total ? ((100 * n) / total).toFixed(1) : '0.0') + '%'

function Bar({ rows, total, scale }: { rows: SpeReport['breakdown']; total: number; scale: number }) {
  let x = 0
  return (
    <svg viewBox="0 0 1000 18" preserveAspectRatio="none" className="w-full h-[18px]">
      {rows.filter((r) => r.count).map((r) => {
        const w = (1000 * r.count) / scale
        const at = x
        x += w
        return (
          <rect key={r.name} x={at} y={0} width={Math.max(w - 1.5, 0.5)} height={18} fill={color(r.name)}>
            <title>{`${r.name}: ${r.count} (${pct(r.count, total)})`}</title>
          </rect>
        )
      })}
    </svg>
  )
}

const merge = (a: SpeReport['breakdown'], b: SpeReport['breakdown']) =>
  [...new Set([...a, ...b].map((r) => r.name))]
const count = (rows: SpeReport['breakdown'], name: string) => rows.find((r) => r.name === name)?.count ?? 0

export default function TimingView({ demos, current }: { demos: Demo[]; current: { id: string; title: string; reports: SpeReport[]; source: string } | null }) {
  const [loaded, setLoaded] = useState<{ id: string; title: string; reports: SpeReport[] }[]>([])
  useEffect(() => {
    Promise.all(demos.map(async (d) => ({
      id: d.id, title: d.title, reports: parseReport(await (await fetch(`traces/${d.report}`)).text()),
    }))).then(setLoaded)
  }, [demos])

  const all = [...(current && !demos.some((d) => d.id === current.id) ? [current] : []), ...loaded]
  const [aKey, setA] = useState('hbrr_unhinted:0')
  const [bKey, setB] = useState('hbrr_hinted:0')
  const options = all.flatMap((s) => s.reports.map((r) => ({
    key: `${s.id}:${r.spe}`, label: s.reports.length > 1 ? `${s.title} · SPE ${r.spe}` : s.title, r,
  })))
  const a = options.find((o) => o.key === aKey) ?? options[0]
  const b = options.find((o) => o.key === bKey) ?? options[1] ?? options[0]
  if (!a || !b) return <div className="p-6 text-slate-500">No timing reports. Run <code>npm run traces</code> or load a trace.</div>

  const scale = Math.max(a.r.cycles, b.r.cycles)
  const metrics: [string, (r: SpeReport) => number, number][] = [
    ['Total cycles', (r) => r.cycles, 0],
    ['Retired instructions', (r) => r.retired, 0],
    ['CPI', (r) => r.cycles / r.retired, 3],
    ['IPC', (r) => r.retired / r.cycles, 3],
    ['Dual-issue % of issue cycles', (r) => r.dualRate, 1],
    ['LS grants lost to DMA', (r) => r.lsDeniedByDma, 0],
  ]
  const signed = (v: number, d: number) => (v > 0 ? '+' : '') + v.toFixed(d)

  const table = (title: string, rows: 'breakdown' | 'single', totalOf: (r: SpeReport) => number) => (
    <table className="w-full mb-8 border-t border-ink">
      <thead>
        <tr className="text-left text-ink border-b border-hair">
          <th className="py-1">{title}</th><th className="text-right">A</th><th className="text-right">%</th>
          <th className="text-right">B</th><th className="text-right">%</th><th className="text-right">B − A</th>
        </tr>
      </thead>
      <tbody>
        {merge(a.r[rows], b.r[rows]).map((name) => {
          const x = count(a.r[rows], name)
          const y = count(b.r[rows], name)
          return (
            <tr key={name} className={`border-b border-slate-100 ${x || y ? '' : 'text-slate-400'}`}>
              <td className="py-0.5">
                {rows === 'breakdown' && <span className="inline-block w-2 h-2 mr-2" style={{ background: color(name) }} />}
                {name}
              </td>
              <td className="text-right">{x}</td><td className="text-right">{pct(x, totalOf(a.r))}</td>
              <td className="text-right">{y}</td><td className="text-right">{pct(y, totalOf(b.r))}</td>
              <td className="text-right">{signed(y - x, 0)}</td>
            </tr>
          )
        })}
      </tbody>
    </table>
  )

  return (
    <div className="h-full overflow-y-auto font-mono text-xs">
      <div className="max-w-5xl mx-auto p-6">
        <div className="grid grid-cols-2 gap-4 mb-4">
          {([['A', a, setA], ['B', b, setB]] as const).map(([tag, o, set]) => (
            <label key={tag} className="flex gap-2 items-center">
              <b className="text-ink">{tag}</b>
              <select className="btn flex-1" value={o.key} onChange={(e) => set(e.target.value)}>
                {options.map((p) => <option key={p.key} value={p.key}>{p.label}</option>)}
              </select>
            </label>
          ))}
        </div>
        <p className="text-slate-500 mb-4">
          Modeled, not measured on hardware. Bundled kernels show spu_cli&apos;s own --timing-report text
          {current && !demos.some((d) => d.id === current.id) ? `; “${current.title}” is ${current.source}` : ''}. Bars share one cycle scale.
        </p>
        {[['A', a], ['B', b]].map(([tag, o]) => {
          const opt = o as typeof a
          return (
            <div key={tag as string} className="flex items-center gap-2 mb-2">
              <b className="w-4 text-ink">{tag as string}</b>
              <div className="flex-1"><Bar rows={opt.r.breakdown} total={opt.r.cycles} scale={scale} /></div>
              <span className="w-24 text-right">{opt.r.cycles} cyc</span>
            </div>
          )
        })}
        <table className="w-full my-6 border-t border-ink">
          <thead><tr className="text-ink border-b border-hair"><th className="text-left py-1">Metric</th><th className="text-right">A</th><th className="text-right">B</th><th className="text-right">B − A</th></tr></thead>
          <tbody>
            {metrics.map(([name, of, d]) => (
              <tr key={name} className="border-b border-slate-100">
                <td className="py-0.5">{name}</td>
                <td className="text-right">{of(a.r).toFixed(d)}</td>
                <td className="text-right">{of(b.r).toFixed(d)}</td>
                <td className="text-right">{signed(of(b.r) - of(a.r), d)}</td>
              </tr>
            ))}
          </tbody>
        </table>
        {table('Cycle breakdown (stall causes)', 'breakdown', (r) => r.cycles)}
        {table('Why single issue', 'single', (r) => r.breakdown.find((x) => x.name === 'single issue')?.count ?? 0)}
      </div>
    </div>
  )
}
