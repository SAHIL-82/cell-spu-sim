import type { ReactNode } from 'react'

export const C = {
  ink: '#0F3D5E', teal: '#0E7490', hair: '#CBD5E1', text: '#334155', mute: '#64748B',
  even: '#1D4ED8', odd: '#0F766E', dma: '#D97706', stall: '#DC2626', wash: '#F8FAFC',
}

export const Defs = () => (
  <defs>
    <linearGradient id="blueprint" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0" stopColor={C.ink} />
      <stop offset="1" stopColor={C.teal} />
    </linearGradient>
  </defs>
)

export function T({ x, y, children, size = 10, color = C.text, anchor = 'start', bold = false }: {
  x: number; y: number; children: ReactNode; size?: number; color?: string
  anchor?: 'start' | 'middle' | 'end'; bold?: boolean
}) {
  return (
    <text x={x} y={y} fontSize={size} textAnchor={anchor} fontWeight={bold ? 700 : 400} style={{ fill: color }}>
      {children}
    </text>
  )
}

export function Block({ x, y, w, h, title, note, selected, alert, onClick, children }: {
  x: number; y: number; w: number; h: number; title: string; note?: string
  selected?: boolean; alert?: boolean; onClick?: () => void; children?: ReactNode
}) {
  return (
    <g onClick={onClick} style={{ cursor: onClick ? 'pointer' : undefined }}>
      <rect x={x} y={y} width={w} height={h} fill="#fff"
        stroke={alert ? C.stall : 'url(#blueprint)'} strokeWidth={selected ? 2.5 : 1} />
      {selected && <rect x={x + 4} y={y + 4} width={w - 8} height={h - 8} fill="none" stroke={C.teal} strokeWidth={0.5} />}
      <T x={x + 8} y={y + 15} size={10.5} color={C.ink} bold>{title}</T>
      {note && <T x={x + w - 8} y={y + 15} size={9} anchor="end" color={alert ? C.stall : C.mute}>{note}</T>}
      {children}
    </g>
  )
}
