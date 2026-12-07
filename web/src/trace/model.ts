// Machine state after cycle T, rebuilt from the events alone. Nothing here
// simulates the hardware: each field changes only when an event says so.
import type { Trace } from './parse'
import { type Ev, hex64, hexNum } from './types'

export interface DmaCommand {
  id: number
  opcode: number
  tag: number
  ea: string
  lsa: number
  size: number
  proxy: boolean
  phase: string
  since: number
}

export interface LsAccess {
  client: string
  address: number
  bytes: number
  first: number
  count: number
  granted: number
}

export interface Fetch {
  client: string
  address: number
  requested: number
}

export interface SpeState {
  /** 32 hex digits, most significant first; undefined means never written (zero). */
  regs: (string | undefined)[]
  written: boolean
  status: number
  pc: number
  retired: number
  fpscr: string
  dma: DmaCommand[]
  ls: LsAccess[]
  fetches: Fetch[]
  lines: Fetch[]
  hint: { phase: string; trigger: number; target: number; cycle: number } | null
  hintReady: boolean
  channels: Record<number, { value: string; write: boolean; cycle: number }>
  blocked: number | null
  reservation: string | null
  lostAt: number | null
  iso: number
  events: { pending: string; count: number }
  dec: { value: string; running: boolean; cycle: number } | null
  tagStatus: { status: string; mask: string } | null
  memWrites: number
}

export interface Packet {
  id: number
  spe: number | null
  op: string
  ea: string
  bytes: number
  stage: 'command' | 'mic-queue' | 'dram' | 'ring-wait' | 'ring' | 'arrived'
  ring: number
  source: number
  destination: number
  hops: number
  done: number
  deny: string | null
}

export interface Snoop {
  cycle: number
  victim: number
  writer: number
  line: string
}

export interface MachineState {
  spes: SpeState[]
  packets: Map<number, Packet>
  /** Cycles of recent MIC bandwidth grants. */
  micGrants: number[]
  micDepth: number
  snoops: Snoop[]
}

export const MIC_WINDOW = 512

const newSpe = (): SpeState => ({
  regs: new Array(128).fill(undefined),
  written: false,
  status: 0,
  pc: 0,
  retired: 0,
  fpscr: '0'.repeat(32),
  dma: [],
  ls: [],
  fetches: [],
  lines: [],
  hint: null,
  hintReady: false,
  channels: {},
  blocked: null,
  reservation: null,
  lostAt: null,
  iso: 0,
  events: { pending: '0x0', count: 0 },
  dec: null,
  tagStatus: null,
  memWrites: 0,
})

export const initialState = (spes: number): MachineState => ({
  spes: Array.from({ length: spes }, newSpe),
  packets: new Map(),
  micGrants: [],
  micDepth: 0,
  snoops: [],
})

function applyPacket(m: MachineState, e: Ev): void {
  if (e.kind === 'eib_command') {
    m.packets.set(e.seq, {
      id: e.seq, spe: e.spe, op: e.op!, ea: e.ea!, bytes: e.bytes!, stage: 'command',
      ring: 0, source: -1, destination: -1, hops: 0, done: 0, deny: null,
    })
    return
  }
  const p = m.packets.get(e.seq)
  if (e.kind === 'mic_grant') {
    m.micGrants.push(e.c)
    while (m.micGrants.length && m.micGrants[0] <= e.c - MIC_WINDOW) m.micGrants.shift()
    m.micDepth = Math.max(0, e.depth! - 1)
  } else if (e.kind === 'mic_queued' || e.kind === 'mic_wait') {
    m.micDepth = e.depth!
  }
  if (!p) return
  const next: Packet = { ...p }
  switch (e.kind) {
    case 'eib_grant': {
      const sd = hexNum(e.src_dst)
      Object.assign(next, { stage: 'ring', ring: e.ring, source: sd & 255, destination: sd >> 8, hops: e.hops, done: 0, deny: null })
      break
    }
    case 'eib_hop': next.done = e.done!; break
    case 'eib_deny':
      next.deny = e.why!
      if (e.why === 'command_bus') break
      next.source = e.source!
      next.destination = e.destination!
      next.stage = e.why === 'ls_deliver' ? 'arrived' : 'ring-wait'
      break
    case 'mic_queued': next.stage = 'mic-queue'; break
    case 'mic_grant': next.stage = 'dram'; break
    case 'mic_done': next.stage = 'ring-wait'; break
    case 'eib_delivered': m.packets.delete(e.seq); return
    default: return
  }
  m.packets.set(e.seq, next)
}

/** Objects held in the state are replaced, never mutated, so clone() can share them. */
export function applyEvent(m: MachineState, e: Ev): void {
  if (e.kind.startsWith('eib_') || e.kind.startsWith('mic_')) return applyPacket(m, e)
  if (e.kind === 'snoop_invalidate') {
    m.snoops.push({ cycle: e.c, victim: e.spe ?? -1, writer: e.writer!, line: e.line_ea! })
    if (m.snoops.length > 12) m.snoops.shift()
    return
  }
  if (e.spe === null) return
  const s = m.spes[e.spe]
  if (!s) return
  switch (e.kind) {
    case 'reg_write':
      s.regs[e.flags] = hex64(e.new_hi) + hex64(e.new_lo)
      break
    case 'fpscr_change': s.fpscr = hex64(e.new_hi) + hex64(e.new_lo); break
    case 'status_change': s.status = hexNum(e.new); break
    case 'pc_set': s.pc = hexNum(e.new); s.written = true; break
    case 'segment_load': s.written = true; break
    case 'issue': s.pc = hexNum(e.pc); break
    case 'insn_execute': s.retired++; break
    case 'flush':
      s.pc = hexNum(e.target)
      s.fetches = s.fetches.filter((f) => f.client === 'hint_fetch')
      s.lines = s.lines.filter((f) => f.client === 'hint_fetch')
      break
    case 'fetch_request':
      s.fetches = [...s.fetches, { client: e.client!, address: hexNum(e.address), requested: e.c }]
      break
    case 'fetch_beat': {
      const address = hexNum(e.address)
      const i = s.fetches.findIndex((f) => f.client === e.client && f.address === address)
      if (i >= 0) {
        s.lines = [...s.lines, s.fetches[i]].slice(-4)
        s.fetches = s.fetches.filter((_, k) => k !== i)
      }
      break
    }
    case 'hint_state': {
      const phase = e.phase!
      if (phase === 'ready') s.hintReady = true
      if (phase === 'armed') s.hintReady = false
      // The hint's own target fetch has no fetch_request event.
      if (phase === 'armed' || phase === 'cancelled') {
        s.fetches = s.fetches.filter((f) => f.client !== 'hint_fetch')
        if (phase === 'armed')
          s.fetches = [...s.fetches, { client: 'hint_fetch', address: hexNum(e.target) & ~63, requested: e.c }]
      }
      // A taken hinted branch abandons the inline stream for the target line.
      if (phase === 'hit' && hexNum(e.target) !== hexNum(e.trigger) + 4) {
        s.fetches = s.fetches.filter((f) => f.client === 'hint_fetch')
        s.lines = []
      }
      s.hint = phase === 'cancelled' ? null
        : { phase, trigger: hexNum(e.trigger), target: hexNum(e.target), cycle: e.c }
      break
    }
    case 'ls_grant': {
      const sub = hexNum(e.subarrays)
      s.ls = [...s.ls.filter((a) => e.c - a.granted < 6), {
        client: e.client!, address: hexNum(e.address), bytes: e.bytes!,
        first: sub & 255, count: sub >> 8, granted: e.c,
      }]
      break
    }
    case 'mem_write': s.memWrites++; break
    case 'channel_read':
    case 'channel_write':
      s.channels = { ...s.channels, [e.channel!]: { value: e.value!, write: e.kind === 'channel_write', cycle: e.c } }
      s.blocked = null
      break
    case 'channel_block': s.blocked = e.channel!; break
    case 'dma_state': {
      const ot = hexNum(e.opcode_tag)
      const proxy = e.flags === 1
      const i = s.dma.findIndex((d) => d.id === e.seq)
      if (e.phase === 'enqueue') {
        const ls = BigInt(e.lsa_size!)
        s.dma = [...s.dma, {
          id: e.seq, opcode: ot & 0xffff, tag: ot >>> 16, ea: e.ea!,
          lsa: Number(ls & 0xffffffffn), size: Number(ls >> 32n), proxy, phase: 'enqueue', since: e.c,
        }]
      } else if (i >= 0) {
        s.dma = e.phase === 'complete'
          ? s.dma.filter((_, k) => k !== i)
          : s.dma.map((d, k) => (k === i ? { ...d, phase: e.phase! } : d))
      }
      break
    }
    case 'reservation_set': s.reservation = e.line_ea!; s.lostAt = null; break
    case 'reservation_lost': s.reservation = null; s.lostAt = e.c; break
    case 'iso_transition': s.iso = Number(e.new); break
    case 'event_raise':
    case 'event_ack': s.events = { pending: e.pending!, count: e.count! }; break
    case 'dec_state':
    case 'dec_tick': s.dec = { value: e.value!, running: e.running === 1, cycle: e.c }; break
    case 'tag_status': s.tagStatus = { status: e.status!, mask: e.mask! }; break
  }
}

export const cloneState = (m: MachineState): MachineState => ({
  spes: m.spes.map((s) => ({ ...s, regs: s.regs.slice() })),
  packets: new Map(m.packets),
  micGrants: m.micGrants.slice(),
  micDepth: m.micDepth,
  snoops: m.snoops.slice(),
})

const STRIDE = 512

/** Per-cycle marks for the timeline. */
export const MARK_STALL = 1
export const MARK_MISPREDICT = 2
export const MARK_DMA = 4

export class Replay {
  private checkpoints: MachineState[] = []
  /** marks[spe][cycle] */
  readonly marks: Uint8Array[]

  constructor(readonly trace: Trace) {
    const { header, events, start, cycles } = trace
    const m = initialState(header.spes)
    this.marks = Array.from({ length: header.spes }, () => new Uint8Array(cycles))
    const stalled = new Uint8Array(header.spes)
    const issued = new Uint8Array(header.spes)
    for (let c = 0; c < cycles; c++) {
      // checkpoints[k] is the state before cycle k * STRIDE.
      if (c % STRIDE === 0) this.checkpoints.push(cloneState(m))
      stalled.fill(0)
      issued.fill(0)
      for (let i = start[c]; i < start[c + 1]; i++) {
        const e = events[i]
        applyEvent(m, e)
        if (e.spe === null || e.spe >= header.spes) continue
        if (e.kind === 'stall') stalled[e.spe] = 1
        else if (e.kind === 'issue') issued[e.spe] = 1
        else if (e.kind === 'flush' && e.reason === 'mispredict') this.marks[e.spe][c] |= MARK_MISPREDICT
        else if (e.kind === 'eib_grant' || (e.kind === 'ls_grant' && e.client === 'dma')) this.marks[e.spe][c] |= MARK_DMA
      }
      for (let s = 0; s < header.spes; s++)
        if (stalled[s] && !issued[s]) this.marks[s][c] |= MARK_STALL
    }
  }

  stateAt(cycle: number): MachineState {
    const { events, start } = this.trace
    const k = Math.floor(cycle / STRIDE)
    const m = cloneState(this.checkpoints[k])
    for (let i = start[k * STRIDE]; i < start[cycle + 1]; i++) applyEvent(m, events[i])
    return m
  }

  eventsAt(cycle: number): Ev[] {
    return this.trace.events.slice(this.trace.start[cycle], this.trace.start[cycle + 1])
  }

  /** The next cycle after `cycle` in which `spe` retires an instruction. */
  nextRetire(cycle: number, spe: number): number {
    const { events, start, cycles } = this.trace
    for (let i = start[Math.min(cycle + 1, cycles)]; i < events.length; i++)
      if (events[i].kind === 'insn_execute' && events[i].spe === spe) return events[i].c
    return cycle
  }
}
