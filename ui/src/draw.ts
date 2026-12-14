// Canvas renderers for the keyboard, the pitch scope and the harmonica bend scope. Called from
// one requestAnimationFrame loop with the latest telemetry; no React involvement per frame.
import { noteName } from './instrument'
import type { AudioInput, Telemetry } from './telemetry'

const FONT = '"Atkinson Hyperlegible", system-ui, sans-serif'
const css = (name: string) => getComputedStyle(document.documentElement).getPropertyValue(name).trim()

export function fit(canvas: HTMLCanvasElement): CanvasRenderingContext2D {
  const dpr = window.devicePixelRatio || 1
  const { width, height } = canvas.getBoundingClientRect()
  if (canvas.width !== Math.round(width * dpr) || canvas.height !== Math.round(height * dpr)) {
    canvas.width = Math.round(width * dpr)
    canvas.height = Math.round(height * dpr)
  }
  const ctx = canvas.getContext('2d')!
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0)
  return ctx
}

// --- Keyboard: 88 keys, A0..C8 -------------------------------------------------------------

const LOW = 21, HIGH = 108
const isBlack = (n: number) => [1, 3, 6, 8, 10].includes(n % 12)

// Held MIDI keys are filled; the note the mic hears (if any) is outlined.
export function drawKeyboard(canvas: HTMLCanvasElement, notes: Telemetry['active_midi_notes'], heard: number | null = null) {
  const ctx = fit(canvas)
  const { width: w, height: h } = canvas.getBoundingClientRect()
  const held = new Map(notes.map((n) => [n.note, n.velocity]))
  const whites = Array.from({ length: HIGH - LOW + 1 }, (_, i) => LOW + i).filter((n) => !isBlack(n))
  const kw = w / whites.length
  const on = css('--stable')
  ctx.clearRect(0, 0, w, h)

  const pos = new Map<number, number>()
  whites.forEach((n, i) => {
    pos.set(n, i * kw)
    const v = held.get(n)
    ctx.fillStyle = v ? on : css('--key-white')
    ctx.globalAlpha = v ? 0.35 + (0.65 * v) / 127 : 1
    ctx.fillRect(i * kw + 0.5, 0, kw - 1, h)
    ctx.globalAlpha = 1
    if (n % 12 === 0) {
      ctx.fillStyle = css('--muted')
      ctx.font = `${Math.min(11, kw * 0.8)}px ${FONT}`
      ctx.textAlign = 'center'
      ctx.fillText(`C${n / 12 - 1}`, i * kw + kw / 2, h - 6)
    }
  })
  for (let n = LOW; n <= HIGH; n++) {
    if (!isBlack(n)) continue
    const x = pos.get(n - 1)! + kw * 0.68
    const v = held.get(n)
    ctx.fillStyle = v ? on : css('--key-black')
    ctx.globalAlpha = v ? 0.45 + (0.55 * v) / 127 : 1
    ctx.fillRect(x, 0, kw * 0.64, h * 0.62)
    ctx.globalAlpha = 1
  }
  if (heard !== null && heard >= LOW && heard <= HIGH) {
    const black = isBlack(heard)
    const x = black ? pos.get(heard - 1)! + kw * 0.68 : pos.get(heard)!
    ctx.strokeStyle = css('--vibrato')
    ctx.lineWidth = 3
    ctx.strokeRect(x + 1.5, 1.5, (black ? kw * 0.64 : kw) - 3, (black ? h * 0.62 : h) - 3)
  }
}

// --- Pitch scope: any instrument, on a grid of note lanes --------------------------------------

export type PitchPoint = { t: number; midi: number | null; state: string }
export type NoteBar = { note: number; on: number; off: number | null } // MIDI, seconds on the sample clock

let center = 64 // smoothed middle of the view, MIDI

// The heard pitch as a line and MIDI notes as bars over the last SCOPE_SECONDS, on semitone
// lanes. The view follows what was played, so a low guitar riff and a high flute line both fit.
export function drawPitchScope(canvas: HTMLCanvasElement, pts: PitchPoint[], bars: NoteBar[], now: number) {
  const ctx = fit(canvas)
  const { width: w, height: h } = canvas.getBoundingClientRect()
  const gutter = 44
  const from = now - SCOPE_SECONDS
  const seen = [...pts.filter((p) => p.midi !== null && p.t > from).map((p) => p.midi!),
                ...bars.filter((b) => (b.off ?? now) > from).map((b) => b.note)]
  const lo0 = seen.length ? Math.min(...seen) : center, hi0 = seen.length ? Math.max(...seen) : center
  const span = Math.max(14, hi0 - lo0 + 4)
  center += ((lo0 + hi0) / 2 - center) * 0.08
  const lo = center - span / 2, hi = center + span / 2
  const y = (m: number) => ((hi - m) / (hi - lo)) * (h - 16) + 8
  const x = (t: number) => gutter + ((t - from) / SCOPE_SECONDS) * (w - gutter)
  ctx.clearRect(0, 0, w, h)

  const laneH = (h - 16) / (hi - lo)
  ctx.font = `12px ${FONT}`
  ctx.textAlign = 'right'
  ctx.textBaseline = 'middle'
  for (let m = Math.ceil(lo); m <= Math.floor(hi); m++) {
    const natural = ![1, 3, 6, 8, 10].includes(m % 12)
    ctx.strokeStyle = css(m % 12 === 0 ? '--lane' : '--lane-faint')
    ctx.lineWidth = 1
    ctx.beginPath()
    ctx.moveTo(gutter, y(m))
    ctx.lineTo(w, y(m))
    ctx.stroke()
    if (natural && (laneH >= 9 || m % 12 === 0)) {
      ctx.fillStyle = css('--muted')
      ctx.fillText(noteName(m), gutter - 8, y(m))
    }
  }

  ctx.fillStyle = css('--stable')
  for (const b of bars) {
    const end = b.off ?? now
    if (end < from) continue
    ctx.globalAlpha = 0.55
    ctx.fillRect(x(Math.max(b.on, from)), y(b.note) - Math.max(3, laneH * 0.4), x(end) - x(Math.max(b.on, from)),
                 Math.max(6, laneH * 0.8))
  }
  ctx.globalAlpha = 1

  ctx.lineWidth = 3
  ctx.lineCap = 'round'
  for (let i = 1; i < pts.length; i++) {
    const a = pts[i - 1], b = pts[i]
    if (a.midi === null || b.midi === null || b.t - a.t > 0.1) continue
    ctx.strokeStyle = stateColor(b.state)
    ctx.beginPath()
    ctx.moveTo(x(a.t), y(a.midi))
    ctx.lineTo(x(b.t), y(b.midi))
    ctx.stroke()
  }
}

// --- Harmonica bend scope: cents below the unbent reed, -250..+50 ------------------------------

export type ScopePoint = { t: number; y: number | null; state: string; hole: number | null; breath: string | null }
export const SCOPE_SECONDS = 6
const Y_MIN = -250, Y_MAX = 50
const LANES = [
  { cents: 0, label: 'Reed' },
  { cents: -50, label: '−½' },
  { cents: -100, label: '−1' },
  { cents: -150, label: '−1½' },
  { cents: -200, label: '−2' },
]

// Cents relative to the unbent reed of the resolved hole: a full-step bend sits on the −2 lane.
export function scopeValue(a: AudioInput | null): number | null {
  if (!a?.pitched || !a.harmonica || a.cents_offset === null) return null
  return Math.max(Y_MIN, Math.min(Y_MAX, a.harmonica.bend_semitones * 100 + a.cents_offset))
}

export function stateColor(state: string): string {
  if (state === 'vibrato') return css('--vibrato')
  if (state === 'bend' || state === 'bend_hold') return css('--bend')
  if (state === 'stable') return css('--stable')
  return css('--muted')
}

export function drawScope(canvas: HTMLCanvasElement, pts: ScopePoint[], now: number) {
  const ctx = fit(canvas)
  const { width: w, height: h } = canvas.getBoundingClientRect()
  const gutter = 44
  const y = (c: number) => ((Y_MAX - c) / (Y_MAX - Y_MIN)) * (h - 16) + 8
  const x = (t: number) => gutter + ((t - (now - SCOPE_SECONDS)) / SCOPE_SECONDS) * (w - gutter)
  ctx.clearRect(0, 0, w, h)

  ctx.font = `13px ${FONT}`
  ctx.textAlign = 'right'
  ctx.textBaseline = 'middle'
  for (const lane of LANES) {
    const whole = lane.cents % 100 === 0
    ctx.strokeStyle = css(whole ? '--lane' : '--lane-faint')
    ctx.lineWidth = 1
    ctx.setLineDash(whole ? [] : [4, 6])
    ctx.beginPath()
    ctx.moveTo(gutter, y(lane.cents))
    ctx.lineTo(w, y(lane.cents))
    ctx.stroke()
    ctx.fillStyle = css('--muted')
    ctx.fillText(lane.label, gutter - 8, y(lane.cents))
  }
  ctx.setLineDash([])

  ctx.lineWidth = 3
  ctx.lineCap = 'round'
  let lastHole: string | null = null
  for (let i = 1; i < pts.length; i++) {
    const a = pts[i - 1], b = pts[i]
    if (a.y === null || b.y === null || b.t - a.t > 0.1) continue
    ctx.strokeStyle = stateColor(b.state)
    ctx.beginPath()
    ctx.moveTo(x(a.t), y(a.y))
    ctx.lineTo(x(b.t), y(b.y))
    ctx.stroke()
  }
  // Hole label where each note starts.
  ctx.textAlign = 'left'
  ctx.textBaseline = 'bottom'
  ctx.fillStyle = css('--ink')
  for (const p of pts) {
    const id = p.y === null || p.hole === null ? null : `${p.breath === 'draw' ? '−' : ''}${p.hole}`
    if (id && id !== lastHole && p.y !== null) ctx.fillText(id, x(p.t) + 4, y(p.y) - 6)
    lastHole = id
  }
}
