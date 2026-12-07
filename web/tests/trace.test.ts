// Loads every generated demo trace. The expected values are the simulator's:
// its timing report text and its own cycle counts.
import { existsSync, readFileSync } from 'node:fs'
import { describe, expect, it } from 'vitest'
import { decode, parseDisassembly, ringElements, speElement } from '../src/trace/isa'
import { Replay, cloneState, applyEvent, initialState } from '../src/trace/model'
import { readTrace } from '../src/trace/parse'
import { collectReport, parseReport } from '../src/trace/report'

const dir = new URL('../public/traces/', import.meta.url)
const file = (name: string) => readFileSync(new URL(name, dir))
const demos: { id: string; trace: string; report: string; dis: string }[] =
  existsSync(new URL('index.json', dir)) ? JSON.parse(file('index.json').toString()) : []

describe('demo traces', () => {
  it('have been generated (npm run traces)', () => expect(demos.length).toBe(6))

  for (const d of demos) {
    it(`${d.id}: report, replay and disassembly agree with the simulator`, async () => {
      const trace = await readTrace(new Blob([file(d.trace)]))
      const cli = parseReport(file(d.report).toString())
      expect(cli.length).toBe(trace.header.spes)
      expect(collectReport(trace)).toEqual(cli)

      const replay = new Replay(trace)
      const end = replay.stateAt(trace.cycles - 1)
      cli.forEach((r) => expect(end.spes[r.spe].retired).toBe(r.retired))
      end.spes.forEach((s) => expect(s.dma).toEqual([]))
      expect(end.packets.size).toBe(0)

      // Checkpointed seeking equals a straight replay.
      const mid = Math.floor(trace.cycles * 0.6)
      const straight = initialState(trace.header.spes)
      for (let i = 0; i < trace.start[mid + 1]; i++) applyEvent(straight, trace.events[i])
      expect(replay.stateAt(mid)).toEqual(cloneState(straight))

      // The mnemonic table decodes what the CLI disassembled and issued.
      const dis = parseDisassembly(file(d.dis).toString())
      for (const e of trace.events) {
        if (e.kind !== 'issue') continue
        const line = dis.get(Number(e.pc))
        expect(line?.word).toBe(Number(e.insn))
        expect(line!.text.split(' ')[0]).toBe(decode(Number(e.insn))!.mnemonic)
      }
    }, 60_000)
  }
})

it('places the SPEs as eib_ring.tsv does', () => {
  expect(ringElements.length).toBe(12)
  expect([0, 1, 2, 3, 4, 5, 6, 7].map(speElement)).toEqual([4, 7, 3, 8, 2, 9, 1, 10])
})
