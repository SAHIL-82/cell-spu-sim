import type { Ev, Header } from './types'

export interface Trace {
  header: Header
  events: Ev[]
  /** Cycle c's events are events[start[c] .. start[c + 1]). */
  start: Int32Array
  cycles: number
}

export class TraceBuilder {
  private header: Header | null = null
  private events: Ev[] = []
  private line = 0

  add(text: string): void {
    this.line++
    if (text.trim() === '') return
    let value: unknown
    try {
      value = JSON.parse(text)
    } catch {
      throw new Error(`line ${this.line}: not JSON`)
    }
    if (this.header === null) {
      const h = value as Header
      if (h.schema !== 'spu-trace' || h.version !== 1) throw new Error('not a spu-trace version 1 file')
      if (!(h.spes >= 1 && h.spes <= 8)) throw new Error('bad SPE count in the header')
      this.header = h
      return
    }
    const e = value as Ev
    const last = this.events.length ? this.events[this.events.length - 1].c : 0
    if (!Number.isInteger(e.c) || e.c < last || typeof e.kind !== 'string')
      throw new Error(`line ${this.line}: not a cycle event in cycle order`)
    this.events.push(e)
  }

  finish(): Trace {
    if (this.header === null) throw new Error('empty trace')
    const events = this.events
    const cycles = events.length ? events[events.length - 1].c + 1 : 0
    if (cycles === 0) throw new Error('the trace has no events')
    if (cycles > 5_000_000) throw new Error('trace too long to view (over 5,000,000 cycles)')
    const start = new Int32Array(cycles + 1)
    let i = 0
    for (let c = 0; c <= cycles; c++) {
      while (i < events.length && events[i].c < c) i++
      start[c] = i
    }
    return { header: this.header, events, start, cycles }
  }
}

export function parseTrace(text: string): Trace {
  const b = new TraceBuilder()
  for (const line of text.split('\n')) b.add(line)
  return b.finish()
}

/** Reads a .jsonl or .jsonl.gz stream line by line. */
export async function readTrace(blob: Blob, progress?: (bytes: number) => void): Promise<Trace> {
  const magic = new Uint8Array(await blob.slice(0, 2).arrayBuffer())
  let stream: ReadableStream<Uint8Array> = blob.stream()
  if (magic[0] === 0x1f && magic[1] === 0x8b)
    stream = stream.pipeThrough(new DecompressionStream('gzip') as ReadableWritablePair<Uint8Array, Uint8Array>)
  const reader = stream.getReader()
  const decoder = new TextDecoder()
  const builder = new TraceBuilder()
  let rest = ''
  let bytes = 0
  let reported = 0
  for (;;) {
    const { done, value } = await reader.read()
    if (done) break
    bytes += value.length
    const lines = (rest + decoder.decode(value, { stream: true })).split('\n')
    rest = lines.pop() ?? ''
    for (const line of lines) builder.add(line)
    if (progress && bytes - reported > 4_000_000) {
      reported = bytes
      progress(bytes)
      await new Promise((r) => setTimeout(r))
    }
  }
  builder.add(rest + decoder.decode())
  return builder.finish()
}
