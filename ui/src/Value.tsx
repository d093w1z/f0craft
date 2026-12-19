import { useRef, useState } from 'react'

// One control for every number: drag up or down (Shift for fine), the arrow keys step it, and the wheel once it has the focus,
// double-click resets it, a click without a drag types it. `fill` draws how far along it is.
export function Value({ value, min, max, step, reset, onChange, label, format, parse = Number, disabled, fill, shortcut }: {
  value: number; min: number; max: number; step: number; reset: number; onChange: (v: number) => void
  label: string; format: (v: number) => string; parse?: (s: string) => number; disabled?: boolean; fill?: boolean; shortcut?: string
}) {
  const [typing, setTyping] = useState(false)
  const drag = useRef<{ y: number; v: number; moved: boolean } | null>(null)
  const clickTimer = useRef(0)
  const set = (v: number) => {
    if (!Number.isFinite(v)) return
    const c = +Math.min(max, Math.max(min, min + Math.round((v - min) / step) * step)).toFixed(6)
    if (c !== value) onChange(c)
  }
  const commit = (text: string) => { setTyping(false); set(parse(text)) }

  if (typing) return (
    <input className="value typing" autoFocus defaultValue={format(value)} aria-label={label}
      onFocus={(e) => e.currentTarget.select()} onBlur={(e) => commit(e.currentTarget.value)}
      onKeyDown={(e) => { if (e.key === 'Enter') commit(e.currentTarget.value); else if (e.key === 'Escape') setTyping(false) }} />
  )
  return (
    <span role="slider" tabIndex={disabled ? -1 : 0} aria-label={label} aria-valuemin={min} aria-valuemax={max}
      aria-valuenow={value} aria-valuetext={format(value)} aria-disabled={disabled || undefined}
      className={`value${disabled ? ' disabled' : ''}${fill ? ' fill' : ''}`}
      style={fill ? { '--fill': `${((value - min) / (max - min)) * 100}%` } as React.CSSProperties : undefined}
      title={`${label}${shortcut ? ` (${shortcut})` : ''}: drag up or down, Shift for fine; double-click resets; click to type`}
      onPointerDown={(e) => {
        clearTimeout(clickTimer.current)
        if (disabled || e.button !== 0) return
        e.currentTarget.setPointerCapture(e.pointerId)
        drag.current = { y: e.clientY, v: value, moved: false }
      }}
      onPointerMove={(e) => {
        const d = drag.current
        if (!d) return
        const dy = d.y - e.clientY
        if (Math.abs(dy) > 3) d.moved = true
        if (d.moved) set(d.v + (dy * (max - min)) / (e.shiftKey ? 1000 : 200))
      }}
      onPointerUp={() => {
        const d = drag.current
        drag.current = null
        if (d && !d.moved) clickTimer.current = window.setTimeout(() => setTyping(true), 250)
      }}
      onDoubleClick={() => { clearTimeout(clickTimer.current); if (!disabled) set(reset) }}
      onWheel={(e) => { if (!disabled && document.activeElement === e.currentTarget) set(value + (e.deltaY < 0 ? step : -step)) }}
      onKeyDown={(e) => {
        if (disabled) return
        const k = { ArrowUp: step, ArrowRight: step, ArrowDown: -step, ArrowLeft: -step, PageUp: step * 10, PageDown: -step * 10 }[e.key]
        if (k) { e.preventDefault(); set(value + k) }
        else if (e.key === 'Home') set(min)
        else if (e.key === 'End') set(max)
        else if (e.key === 'Enter') setTyping(true)
        else if (e.key === 'Delete' || e.key === 'Backspace') set(reset)
      }}>{format(value)}</span>
  )
}
