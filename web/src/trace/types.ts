// The spu-trace v1 JSONL schema (src/trace/jsonl.cpp). 64-bit values are hex
// strings; the optional fields are the per-kind args.
export type Profile = 'cell' | 'celledp'

export interface Header {
  schema: 'spu-trace'
  version: number
  profile: Profile
  spes: number
}

export interface Ev {
  c: number
  spe: number | null
  comp: string
  kind: string
  seq: number
  pc: string
  insn: string
  flags: number
  // stall, flush, issue, pipes
  reason?: string
  pipe?: number
  slot?: number
  detail?: number
  stage?: number
  latency?: number
  target?: string
  // registers
  reg?: number
  port?: number
  producer_seq?: number
  producer_stage?: number
  old?: string | number
  new?: string | number
  old_hi?: string
  old_lo?: string
  new_hi?: string
  new_lo?: string
  // Local Store and front end
  client?: string
  address?: string
  bytes?: number
  subarrays?: string
  loser?: string
  winner?: string
  write?: number
  phase?: string
  trigger?: string
  data_hi?: string
  data_lo?: string
  // channels, events, MFC
  channel?: number
  value?: string
  bits?: string
  pending?: string
  count?: number
  running?: number
  opcode_tag?: string
  opcode?: number | string
  ea?: string
  lsa_size?: string
  lsa?: string
  line_ea?: string
  status?: string
  mask?: string
  // EIB and MIC
  ring?: number
  src_dst?: string
  hops?: number
  element?: number
  done?: number
  op?: string
  why?: string
  source?: number
  destination?: number
  depth?: number
  next_free?: number
  writer?: number
  write_ea?: string
  code?: string
}

export const hexNum = (s: string | number | undefined): number => Number(s ?? 0)
export const hex = (n: number, width = 5): string => '0x' + n.toString(16).padStart(width, '0')
export const hex64 = (s: string | undefined): string => (s ?? '0x0').slice(2).padStart(16, '0')
