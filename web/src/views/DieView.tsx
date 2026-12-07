// The single-SPE die: a schematic, not a physical floorplan. Every lit element
// corresponds to an event of cycle T or to state rebuilt from earlier events.
import { Block, C, Defs, T } from '../components/svg'
import { type Frame, type Listing, type Slot, insnText } from '../frame'
import { channelName, decode, freezeCycles, mfcName, unitBlock, type UnitBlock } from '../trace/isa'
import type { SpeState } from '../trace/model'
import { type Profile, hex } from '../trace/types'

const READ_STAGES = ['memdec', 'Dist', 'WL', 'SA', 'RL', 'WB']
const WRITE_STAGES = ['W1', 'W2', 'W3', 'W4']
const ISO = ['NORMAL', 'LOADING', 'LOAD FAILED', 'ISOLATED', 'EXITING']
const clientColor = (c: string) => (c === 'dma' ? C.dma : c === 'load' || c === 'store' ? C.odd : C.ink)
const pipeColor = (pipe: number) => (pipe === 0 ? C.even : C.odd)
const clip = (s: string, n: number) => (s.length > n ? s.slice(0, n - 1) + '…' : s)

interface Props {
  spe: number
  profile: Profile
  cycle: number
  state: SpeState
  f: Frame
  listing: Listing
  selected: string | null
  select: (id: string) => void
}

export default function DieView(props: Props) {
  const { spe, profile, cycle, state, f, listing, selected, select } = props
  const block = (id: string) => ({ selected: selected === id, onClick: () => select(id) })

  // --- Local Store ---------------------------------------------------------
  const lit = new Map<number, { color: string; array: boolean }>()
  const accesses = f.lsStages.map((e) => {
    const address = Number(e.address)
    const grant = state.ls.find((a) => a.client === e.client && a.address === address && cycle - a.granted + 1 === e.stage)
    if (grant)
      for (let i = grant.first; i < grant.first + grant.count; i++)
        // Stage 4 is where the array is read or written (assumed in the model).
        if (!lit.get(i)?.array) lit.set(i, { color: clientColor(e.client!), array: e.stage === 4 })
    return { client: e.client!, address, stage: e.stage!, write: e.write === 1 }
  })
  const winner = f.grants[0]?.client
  const losers = f.denies.map((e) => e.loser!)
  const tiers = [
    { label: 'P1 DMA', has: (c: string) => c === 'dma', color: C.dma },
    { label: 'P2 LS', has: (c: string) => c === 'load' || c === 'store', color: C.odd },
    { label: 'P3 IFetch', has: (c: string) => c.endsWith('fetch'), color: C.ink },
  ]

  // --- Issue ---------------------------------------------------------------
  const dual = f.issues.length >= 2
  const stall = f.stalls[0]
  const pairSlot = (odd: boolean) => {
    const here = (pc: string) => ((Number(pc) & 4) !== 0) === odd
    const issued = f.issues.find((e) => here(e.pc))
    if (issued) return { e: issued, status: `ISSUED → pipe ${issued.pipe}`, color: pipeColor(issued.pipe!) }
    const held = f.stalls.find((e) => here(e.pc))
    if (held) return { e: held, status: `HELD: ${held.reason}`, color: C.stall }
    return null
  }

  // --- Units ---------------------------------------------------------------
  const depth = profile === 'cell' ? 7 : 9
  const fpd = profile === 'cell' ? 13 : 9
  const units: { id: UnitBlock; label: string; pipe: number; stages: number }[] = [
    { id: 'FXU', label: 'FXU  fixed', pipe: 0, stages: depth },
    { id: 'FP6', label: 'FP6  single', pipe: 0, stages: 6 },
    { id: 'FP7', label: 'FP7  int mul / cvt', pipe: 0, stages: 7 },
    { id: 'FPD', label: `FPD  double · ${fpd} stages`, pipe: 0, stages: fpd },
    { id: 'SHUF', label: 'Permute / Shift', pipe: 1, stages: depth },
    { id: 'LSU', label: 'LSU  load/store/hint', pipe: 1, stages: depth },
    { id: 'BR', label: 'Branch', pipe: 1, stages: depth },
    { id: 'CH', label: 'Channel / SPR', pipe: 1, stages: depth },
    { id: 'EST', label: 'frest / frsqest', pipe: 1, stages: depth },
  ]
  const inUnit = (id: UnitBlock) => f.slots.filter((s) => unitBlock(s.word) === id)
  const freeze = f.slots.reduce((best, s) => {
    const info = decode(s.word)
    const n = info ? freezeCycles(info, profile) : 0
    const age = s.stage - 1
    return n > 0 && age >= 1 && age <= n ? Math.max(best, n - age + 1) : best
  }, 0)

  const unitRow = (u: (typeof units)[number], y: number) => {
    const slots = inUnit(u.id)
    const cell = Math.min(24, 312 / (Math.max(u.stages, 13) + 1))
    const x0 = 892
    // Past its unit's last stage a result is staged on to register-file write.
    const at = (k: number): Slot | undefined =>
      k < u.stages ? slots.find((s) => s.stage === k + 1) : slots.find((s) => s.stage > u.stages)
    const first = slots[0]
    return (
      <Block key={u.id} x={884} y={y} w={372} h={50} title={u.label}
        note={first ? clip(insnText(listing, first.pc, first.word), 26) + (slots.length > 1 ? ` +${slots.length - 1}` : '') : undefined}
        {...block(`unit:${u.id}`)}>
        {Array.from({ length: u.stages + 1 }, (_, k) => {
          const s = at(k)
          return (
            <g key={k}>
              <rect x={x0 + k * (cell + 2)} y={y + 23} width={cell} height={19}
                fill={s ? pipeColor(u.pipe) : '#fff'} fillOpacity={s && k >= u.stages ? 0.45 : 1}
                stroke={s ? pipeColor(u.pipe) : C.hair} strokeWidth={0.8} />
              <T x={x0 + k * (cell + 2) + cell / 2} y={y + 36} size={8} anchor="middle" color={s ? '#fff' : '#94A3B8'}>
                {k < u.stages ? k + 1 : 'wb'}
              </T>
            </g>
          )
        })}
      </Block>
    )
  }

  const spuQueue = state.dma.filter((d) => !d.proxy)
  const proxyQueue = state.dma.filter((d) => d.proxy)
  const queue = (x: number, y: number, n: number, list: typeof state.dma, perRow: number) =>
    Array.from({ length: n }, (_, i) => {
      const d = list[i]
      const cx = x + (i % perRow) * 46
      const cy = y + Math.floor(i / perRow) * 36
      return (
        <g key={i}>
          <rect x={cx} y={cy} width={43} height={32} fill={d ? '#FFFBEB' : '#fff'} stroke={d ? C.dma : C.hair} />
          {d ? (
            <>
              <T x={cx + 21} y={cy + 13} size={8} anchor="middle" color={C.dma} bold>{mfcName.get(d.opcode) ?? hex(d.opcode, 2)}</T>
              <T x={cx + 21} y={cy + 25} size={8} anchor="middle">t{d.tag}·{d.size}B</T>
            </>
          ) : (
            <T x={cx + 21} y={cy + 20} size={8} anchor="middle" color="#94A3B8">{i}</T>
          )}
        </g>
      )
    })

  const recentChannels = Object.entries(state.channels).sort((a, b) => b[1].cycle - a[1].cycle).slice(0, 4)
  const lostNow = f.events.some((e) => e.kind === 'reservation_lost' || e.kind === 'snoop_invalidate')
  const bypassPipes = new Set<number>(f.bypasses.map((e) => (e.port! < 3 ? 0 : 1)))

  return (
    <svg viewBox="0 0 1280 800" className="w-full h-full" preserveAspectRatio="xMidYMid meet">
      <Defs />
      <rect x={6} y={6} width={1268} height={788} fill="none" stroke="url(#blueprint)" strokeWidth={2} />
      <rect x={11} y={11} width={1258} height={778} fill="none" stroke="url(#blueprint)" strokeWidth={0.6} />

      <rect x={24} y={22} width={150} height={34} fill="url(#blueprint)" />
      <T x={99} y={44} size={15} anchor="middle" color="#fff" bold>CELL SPE {spe}</T>
      <T x={188} y={36} size={10} color={C.mute}>{profile === 'cell' ? 'Cell/B.E.' : 'PowerXCell 8i'} · logical schematic, not to scale</T>
      <T x={188} y={50} size={10} color={C.mute}>cycle {cycle} · PC {hex(state.pc)} · status {hex(state.status, 1)} · retired {state.retired}</T>

      {/* Local Store */}
      <Block x={24} y={68} w={396} h={414} title="LOCAL STORE · 256 KB SRAM" note="single port" {...block('ls')}>
        {[0, 1, 2, 3].map((bank) => {
          const bx = 36 + (bank % 2) * 190
          const by = 92 + Math.floor(bank / 2) * 138
          return (
            <g key={bank}>
              <rect x={bx} y={by} width={182} height={130} fill={C.wash} stroke="url(#blueprint)" />
              <T x={bx + 6} y={by + 13} size={9} color={C.ink} bold>LS{bank} · mem64k</T>
              <T x={bx + 176} y={by + 13} size={8} anchor="end" color={C.mute}>{hex(bank * 0x10000)}</T>
              {Array.from({ length: 32 }, (_, i) => {
                const hit = lit.get(bank * 32 + i)
                return (
                  <rect key={i} x={bx + 6 + (i % 8) * 21.5} y={by + 19 + Math.floor(i / 8) * 27} width={19} height={24}
                    fill={hit ? hit.color : '#fff'} fillOpacity={hit ? (hit.array ? 1 : 0.35) : 1}
                    stroke={hit ? hit.color : C.hair} strokeWidth={0.8} />
                )
              })}
            </g>
          )
        })}
        <T x={36} y={382} size={9} color={C.mute}>read pipeline</T>
        {READ_STAGES.map((name, k) => {
          const a = accesses.find((v) => !v.write && v.stage === k + 1)
          return (
            <g key={name}>
              <rect x={36 + k * 62} y={388} width={58} height={34} fill={a ? clientColor(a.client) : '#fff'} stroke={a ? clientColor(a.client) : C.hair} />
              <T x={65 + k * 62} y={402} size={9} anchor="middle" color={a ? '#fff' : C.text} bold>{name}</T>
              <T x={65 + k * 62} y={415} size={7.5} anchor="middle" color="#fff">{a ? hex(a.address) : ''}</T>
            </g>
          )
        })}
        <T x={36} y={438} size={9} color={C.mute}>write pipeline · wacc / wtb (stage split assumed)</T>
        {WRITE_STAGES.map((name, k) => {
          const a = accesses.find((v) => v.write && v.stage === k + 1)
          return (
            <g key={name}>
              <rect x={36 + k * 94} y={444} width={90} height={28} fill={a ? clientColor(a.client) : '#fff'} stroke={a ? clientColor(a.client) : C.hair} />
              <T x={81 + k * 94} y={462} size={9} anchor="middle" color={a ? '#fff' : C.text}>{a ? `${name} ${hex(a.address)}` : name}</T>
            </g>
          )
        })}
      </Block>

      {/* Arbiter */}
      <Block x={24} y={492} w={396} h={96} title="3-TIER PORT ARBITER" note="P1 > P2 > P3" alert={losers.length > 0} {...block('arbiter')}>
        {tiers.map((t, i) => {
          const won = winner !== undefined && t.has(winner)
          const lost = losers.filter(t.has)
          const color = won ? t.color : lost.length ? C.stall : C.hair
          return (
            <g key={t.label}>
              <rect x={36 + i * 126} y={518} width={120} height={58} fill={won ? t.color : '#fff'} stroke={color} strokeWidth={lost.length ? 1.8 : 1} />
              <T x={96 + i * 126} y={534} size={10} anchor="middle" bold color={won ? '#fff' : C.ink}>{t.label}</T>
              <T x={96 + i * 126} y={550} size={9} anchor="middle" color={won ? '#fff' : lost.length ? C.stall : C.mute}>
                {won ? `WINS · ${winner}` : lost.length ? 'DENIED' : 'idle'}
              </T>
              <T x={96 + i * 126} y={566} size={8} anchor="middle" color={C.stall}>{lost.length ? clip(lost.join(', '), 22) : ''}</T>
            </g>
          )
        })}
      </Block>

      {/* ILB */}
      <Block x={436} y={68} w={432} h={128} title="3.5-LINE ILB + HBR" note={`${state.fetches.length} fetch(es) in flight`} {...block('ilb')}>
        {[
          { label: '0.5 issue', w: 66, hot: f.issues.length > 0, text: f.issues.length ? hex(Number(f.issues[0].pc) & ~63) : '' },
          { label: '2.0 inline', w: 220, hot: false, text: [...new Map([...state.lines, ...state.fetches].filter((l) => l.client !== 'hint_fetch').map((l) => [l.address, hex(l.address) + (state.fetches.includes(l) ? ' …' : '')])).values()].slice(-2).join('   ') },
          { label: '1.0 SMBTB', w: 116, hot: false, text: state.hint ? hex(state.hint.target & ~63) : '' },
        ].map((b, i, all) => {
          const x = 448 + all.slice(0, i).reduce((s, v) => s + v.w + 5, 0)
          return (
            <g key={b.label}>
              <rect x={x} y={92} width={b.w} height={40} fill={C.wash} stroke={b.hot ? C.ink : C.hair} strokeWidth={b.hot ? 1.8 : 1} />
              <T x={x + 6} y={106} size={9} color={C.ink} bold>{b.label}</T>
              <T x={x + 6} y={124} size={9}>{b.text}</T>
            </g>
          )
        })}
        <T x={448} y={152} size={10} color={C.ink} bold>HBR</T>
        {['armed', 'ready', 'hit'].map((phase, i) => {
          const on = state.hint !== null && (state.hint.phase === phase || (phase === 'ready' && state.hintReady))
          return (
            <g key={phase}>
              <rect x={482 + i * 64} y={141} width={58} height={16} fill={on ? C.ink : '#fff'} stroke={on ? C.ink : C.hair} />
              <T x={511 + i * 64} y={153} size={9} anchor="middle" color={on ? '#fff' : C.mute}>{phase}</T>
            </g>
          )
        })}
        <T x={680} y={153} size={9} color={state.hint?.phase === 'stall' || state.hint?.phase === 'ignored' ? C.stall : C.text}>
          {state.hint ? `${state.hint.phase}: ${hex(state.hint.trigger)}→${hex(state.hint.target)}` : 'no active hint'}
        </T>
        <T x={448} y={180} size={9} color={f.flushes.length ? C.stall : C.mute}>
          {f.flushes.length ? `FLUSH (${f.flushes[0].reason}) → ${f.flushes[0].target}` : 'line addresses derived from fetch events'}
        </T>
      </Block>

      {/* Dual issue */}
      <Block x={436} y={206} w={432} h={142} title="DUAL-ISSUE CONTROL" alert={!f.issues.length && !!stall} {...block('issue')}>
        <rect x={756} y={211} width={104} height={16} fill={dual ? C.ink : f.issues.length ? '#fff' : stall ? C.stall : '#fff'} stroke={f.issues.length ? C.ink : stall ? C.stall : C.hair} />
        <T x={808} y={223} size={9} anchor="middle" bold color={dual || (!f.issues.length && stall) ? '#fff' : C.ink}>
          {dual ? 'DUAL ISSUE' : f.issues.length ? 'SINGLE ISSUE' : stall ? 'STALL' : 'NO ISSUE'}
        </T>
        {[false, true].map((odd, i) => {
          const s = pairSlot(odd)
          const y = 234 + i * 40
          return (
            <g key={i}>
              <rect x={448} y={y} width={408} height={36} fill="#fff" stroke={s?.color ?? C.hair} strokeWidth={s ? 1.6 : 1} />
              <T x={456} y={y + 14} size={9} color={C.mute}>{odd ? 'PC&4 = 4 (odd word)' : 'PC&4 = 0 (even word)'}</T>
              <T x={848} y={y + 14} size={9} anchor="end" color={s?.color ?? C.mute}>{s?.status ?? '—'}</T>
              <T x={456} y={y + 29} size={11} bold>{s ? `${hex(Number(s.e.pc))}  ${clip(insnText(listing, Number(s.e.pc), Number(s.e.insn) || (listing.get(Number(s.e.pc))?.word ?? 0)), 44)}` : ''}</T>
            </g>
          )
        })}
        <T x={448} y={330} size={10} color={stall ? C.stall : C.mute} bold={!!stall}>
          {stall ? `stall: ${stall.reason}${stall.reason === 'raw_hazard' ? (stall.detail === 128 ? ' on FPSCR' : ` on r${stall.detail}`) : stall.reason?.startsWith('channel') ? ` on ${channelName.get(stall.detail!)}` : ''}` : 'no stall this cycle'}
        </T>
      </Block>

      {/* GPR */}
      <Block x={436} y={358} w={432} h={230} title="GPR ARRAY · 128 × 128-bit" note="■ read  ■ written" {...block('gpr')}>
        {Array.from({ length: 128 }, (_, r) => {
          const x = 448 + (r % 16) * 25.6
          const y = 382 + Math.floor(r / 16) * 24
          const w = f.writes.has(r)
          const rd = f.reads.has(r)
          const used = state.regs[r] !== undefined
          return (
            <g key={r}>
              <rect x={x} y={y} width={23} height={21} fill={w ? C.ink : rd ? C.teal : used ? '#E2E8F0' : '#fff'} stroke={w || rd ? C.ink : C.hair} strokeWidth={0.8} />
              {w && rd && <rect x={x} y={y + 14} width={23} height={7} fill={C.teal} />}
              <T x={x + 11.5} y={y + 14} size={8} anchor="middle" color={w || rd ? '#fff' : used ? C.text : '#94A3B8'}>{r}</T>
            </g>
          )
        })}
      </Block>

      {/* Forwarding */}
      <Block x={436} y={598} w={432} h={40} title="6-PORT FORWARDING" {...block('gpr')}>
        {[0, 1, 2, 3, 4, 5].map((port) => {
          const b = f.bypasses.find((e) => e.port === port)
          const x = 580 + port * 47
          return (
            <g key={port}>
              <rect x={x} y={606} width={43} height={24} fill={b ? pipeColor(port < 3 ? 0 : 1) : '#fff'} stroke={b ? pipeColor(port < 3 ? 0 : 1) : C.hair} />
              <T x={x + 21} y={622} size={9} anchor="middle" color={b ? '#fff' : C.mute}>{b ? `r${b.reg}` : `p${port}`}</T>
            </g>
          )
        })}
      </Block>
      {[0, 1].map((pipe) => (
        <path key={pipe} d={pipe === 0 ? 'M 884 150 H 876 V 618 H 868' : 'M 884 470 H 872 V 626 H 868'} fill="none"
          stroke={bypassPipes.has(pipe) ? pipeColor(pipe) : C.hair} strokeWidth={bypassPipes.has(pipe) ? 2.5 : 1} />
      ))}

      {/* Pipes */}
      <T x={884} y={34} size={11} color={C.even} bold>PIPE 0 · EVEN</T>
      {freeze > 0 && (
        <g>
          <rect x={1060} y={22} width={196} height={17} fill={C.stall} />
          <T x={1158} y={34} size={10} anchor="middle" color="#fff" bold>FPD FREEZE · {freeze} left of 6</T>
        </g>
      )}
      {units.slice(0, 4).map((u, i) => unitRow(u, 44 + i * 55))}
      <T x={884} y={282} size={11} color={C.odd} bold>PIPE 1 · ODD</T>
      {units.slice(4).map((u, i) => unitRow(u, 290 + i * 59))}

      {/* MFC strip */}
      <Block x={24} y={650} w={380} h={130} title="SPU DMA QUEUE · 16" note={`${spuQueue.length} used (incl. atomics)`} {...block('dma')}>
        {queue(34, 674, 16, spuQueue, 8)}
        <T x={34} y={766} size={9} color={C.mute}>{state.tagStatus ? `tag status ${state.tagStatus.status} / mask ${state.tagStatus.mask}` : ''}</T>
      </Block>
      <Block x={412} y={650} w={204} h={130} title="PROXY QUEUE · 8" {...block('proxy')}>
        {queue(422, 674, 8, proxyQueue, 4)}
      </Block>
      <Block x={624} y={650} w={300} h={130} title="CHANNELS / MBOX / DEC" alert={state.blocked !== null} {...block('channels')}>
        {recentChannels.map(([ch, v], i) => (
          <T key={ch} x={634} y={682 + i * 17} size={9} color={v.cycle === cycle ? C.dma : C.text}>
            {v.write ? 'wr' : 'rd'} {channelName.get(Number(ch))} = {v.value}
          </T>
        ))}
        <T x={634} y={754} size={9} color={state.blocked !== null ? C.stall : C.mute} bold={state.blocked !== null}>
          {state.blocked !== null ? `BLOCKED on ${channelName.get(state.blocked)}` : 'not blocked'}
        </T>
        <T x={634} y={770} size={9} color={C.mute}>events {state.events.pending} · dec {state.dec?.value ?? 'no events'}</T>
      </Block>
      <Block x={932} y={650} w={180} h={130} title="ATO · LOCK LINE" alert={lostNow} {...block('ato')}>
        <T x={942} y={688} size={10} bold color={state.reservation ? C.dma : C.mute}>{state.reservation ? 'RESERVED' : 'no reservation'}</T>
        <T x={942} y={706} size={11}>{state.reservation ?? ''}</T>
        <T x={942} y={738} size={10} color={C.stall} bold>{lostNow ? 'Lr: SNOOP LOSS' : ''}</T>
        <T x={942} y={766} size={9} color={C.mute}>{state.lostAt !== null ? `last lost at ${state.lostAt}` : ''}</T>
      </Block>
      <Block x={1120} y={650} w={136} h={130} title="ISOLATION" {...block('iso')}>
        <rect x={1132} y={680} width={112} height={56} fill={state.iso ? '#FFFBEB' : '#fff'} stroke={state.iso ? C.dma : C.hair} />
        <rect x={1137} y={685} width={102} height={46} fill="none" stroke={state.iso ? C.dma : C.hair} />
        <T x={1188} y={712} size={10} anchor="middle" bold>{ISO[state.iso]}</T>
        <T x={1188} y={766} size={9} anchor="middle" color={C.mute}>vault status</T>
      </Block>
    </svg>
  )
}
