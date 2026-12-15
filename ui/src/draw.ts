// Canvas renderers for the keyboard, the pitch scope and the harmonica bend scope. Called from
// one requestAnimationFrame loop with the latest telemetry; no React involvement per frame.
import { theme } from './theme'
import { GUITAR, GUITAR_FRETS, HARP_BLOW, HARP_DRAW, harpOffset, NOTE, noteName } from './instrument'
import type { AudioInput, Harmonica, Telemetry } from './telemetry'

const FONT = '"Atkinson Hyperlegible", system-ui, sans-serif'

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

// Held MIDI keys are filled; the note the mic hears (if any) is outlined. While the Studio plays
// a part: the part's notes due now are marked with a bar along the key's top and a ring, the next
// one coming with a dashed ring.
export type Expected = { now: number[]; next: number[] }
export function drawKeyboard(canvas: HTMLCanvasElement, notes: Telemetry['active_midi_notes'], heard: number | null = null,
                             expected: Expected = { now: [], next: [] }) {
  const ctx = fit(canvas)
  const { width: w, height: h } = canvas.getBoundingClientRect()
  // A key the pedal holds after release draws at half strength.
  const held = new Map(notes.map((n) => [n.note, n.sustained ? n.velocity / 2 : n.velocity]))
  const whites = Array.from({ length: HIGH - LOW + 1 }, (_, i) => LOW + i).filter((n) => !isBlack(n))
  const kw = w / whites.length
  const on = theme['pitch-stable']
  ctx.clearRect(0, 0, w, h)

  const pos = new Map<number, number>()
  whites.forEach((n, i) => {
    pos.set(n, i * kw)
    const v = held.get(n)
    ctx.fillStyle = v ? on : theme['key-white']
    ctx.globalAlpha = v ? 0.35 + (0.65 * v) / 127 : 1
    ctx.fillRect(i * kw + 0.5, 0, kw - 1, h)
    ctx.globalAlpha = 1
    if (n % 12 === 0) {
      ctx.fillStyle = theme['text-muted']
      ctx.font = `${Math.min(11, kw * 0.8)}px ${FONT}`
      ctx.textAlign = 'center'
      ctx.fillText(`C${n / 12 - 1}`, i * kw + kw / 2, h - 6)
    }
  })
  for (let n = LOW; n <= HIGH; n++) {
    if (!isBlack(n)) continue
    const x = pos.get(n - 1)! + kw * 0.68
    const v = held.get(n)
    ctx.fillStyle = v ? on : theme['key-black']
    ctx.globalAlpha = v ? 0.45 + (0.55 * v) / 127 : 1
    ctx.fillRect(x, 0, kw * 0.64, h * 0.62)
    ctx.globalAlpha = 1
  }
  const key = (n: number) => {
    const black = isBlack(n)
    return { x: black ? pos.get(n - 1)! + kw * 0.68 : pos.get(n)!, w: black ? kw * 0.64 : kw, h: black ? h * 0.62 : h }
  }
  const inRange = (n: number) => n >= LOW && n <= HIGH
  ctx.strokeStyle = theme['text-muted']
  ctx.lineWidth = 2
  ctx.setLineDash([4, 3])
  for (const n of expected.next.filter((n) => inRange(n) && !expected.now.includes(n))) {
    const k = key(n)
    ctx.strokeRect(k.x + 2, 2, k.w - 4, k.h - 4)
  }
  ctx.setLineDash([])
  for (const n of expected.now.filter(inRange)) {
    const k = key(n)
    ctx.fillStyle = theme['accent-select']
    ctx.globalAlpha = 0.3
    ctx.fillRect(k.x + 1, 0, k.w - 2, k.h)
    ctx.globalAlpha = 1
    ctx.fillRect(k.x + 1, 0, k.w - 2, 6)
    ctx.strokeStyle = theme['accent-select']
    ctx.lineWidth = 2
    ctx.strokeRect(k.x + 2, 1, k.w - 4, k.h - 3)
  }
  if (heard !== null && inRange(heard)) {
    const k = key(heard)
    ctx.strokeStyle = theme['pitch-stable']
    ctx.lineWidth = 3
    ctx.strokeRect(k.x + 1.5, 1.5, k.w - 3, k.h - 3)
  }
}

// The part's notes due at song time `at` and the next note(s) to start within `ahead` seconds.
export function expectedAt(notes: { pitch_midi: number; start_sec: number; duration_sec: number }[], at: number, ahead = 2): Expected {
  const now = notes.filter((n) => n.start_sec <= at && at < n.start_sec + n.duration_sec).map((n) => n.pitch_midi)
  const later = notes.filter((n) => n.start_sec > at && n.start_sec - at < ahead)
  const first = Math.min(...later.map((n) => n.start_sec))
  return { now, next: later.filter((n) => n.start_sec - first < 0.03).map((n) => n.pitch_midi) }
}

// --- Pitch scope: any instrument, on a grid of note lanes --------------------------------------

export type PitchPoint = { t: number; midi: number | null; state: string }
// MIDI, seconds on the sample clock. bend: the pitch wheel from its first move on, [time, semitones].
export type NoteBar = { note: number; on: number; off: number | null; bend?: [number, number][] }

let center = 64 // smoothed middle of the view, MIDI

// The heard pitch as a line and MIDI notes as bars over the last SCOPE_SECONDS, on semitone
// lanes. The view follows what was played, so a low guitar riff and a high flute line both fit.
export function drawPitchScope(canvas: HTMLCanvasElement, pts: PitchPoint[], bars: NoteBar[], now: number) {
  const ctx = fit(canvas)
  const { width: w, height: h } = canvas.getBoundingClientRect()
  const gutter = 44
  const from = now - SCOPE_SECONDS
  const seen = [...pts.filter((p) => p.midi !== null && p.t > from).map((p) => p.midi!),
                ...bars.filter((b) => (b.off ?? now) > from).flatMap((b) => [b.note, ...(b.bend ?? []).filter(([t]) => t > from).map(([, st]) => b.note + st)])]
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
    ctx.strokeStyle = m % 12 === 0 ? theme['grid-bar'] : theme['grid-beat']
    ctx.lineWidth = 1
    ctx.beginPath()
    ctx.moveTo(gutter, y(m))
    ctx.lineTo(w, y(m))
    ctx.stroke()
    if (natural && (laneH >= 9 || m % 12 === 0)) {
      ctx.fillStyle = theme['text-muted']
      ctx.fillText(noteName(m), gutter - 8, y(m))
    }
  }

  ctx.fillStyle = theme['pitch-stable']
  for (const b of bars) {
    const end = b.off ?? now
    if (end < from) continue
    ctx.globalAlpha = 0.55
    const thick = Math.max(6, laneH * 0.8), start = x(Math.max(b.on, from))
    const straight = b.bend ? Math.max(b.bend[0][0], from) : end
    ctx.fillRect(start, y(b.note) - thick / 2, x(straight) - start, thick)
    if (!b.bend) continue
    ctx.strokeStyle = theme['pitch-bend']
    ctx.lineWidth = thick
    ctx.lineCap = 'butt'
    ctx.lineJoin = 'round'
    ctx.beginPath()
    b.bend.forEach(([t, st], i) => { if (t >= from || b.bend![i + 1]?.[0] >= from) ctx.lineTo(x(Math.max(t, from)), y(b.note + st)) })
    ctx.lineTo(x(end), y(b.note + b.bend[b.bend.length - 1][1]))
    ctx.stroke()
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
  if (state === 'vibrato') return theme['pitch-vibrato']
  if (state === 'bend' || state === 'bend_hold') return theme['pitch-bend']
  if (state === 'stable') return theme['pitch-stable']
  return theme['text-muted']
}

// The maps light the heard note even while it settles; the scopes keep grey for transitions.
const litColor = (state: string) => (state === 'transition' || state === 'unpitched' ? theme['pitch-stable'] : stateColor(state))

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
    ctx.strokeStyle = whole ? theme['grid-bar'] : theme['grid-beat']
    ctx.lineWidth = 1
    ctx.setLineDash(whole ? [] : [4, 6])
    ctx.beginPath()
    ctx.moveTo(gutter, y(lane.cents))
    ctx.lineTo(w, y(lane.cents))
    ctx.stroke()
    ctx.fillStyle = theme['text-muted']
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
  ctx.fillStyle = theme['text-primary']
  for (const p of pts) {
    const id = p.y === null || p.hole === null ? null : `${p.breath === 'draw' ? '−' : ''}${p.hole}`
    if (id && id !== lastHole && p.y !== null) ctx.fillText(id, x(p.t) + 4, y(p.y) - 6)
    lastHole = id
  }
}

// --- Harmonica hole map: blow above, draw below, the bends each hole has beyond them ----------

// Each hole bends on the side whose reed is higher, by one semitone less than the gap between
// its reeds: draw 1-4 and 6, blow 8-10. The heard hole is lit, and so is the bend it reaches.
export function drawHarp(canvas: HTMLCanvasElement, key: string, h: Harmonica | null) {
  const ctx = fit(canvas)
  const { width: w, height: hgt } = canvas.getBoundingClientRect()
  const off = harpOffset(key)
  const cw = w / 10
  const strip = 18, row = (hgt - 2 * strip - 22) / 2
  const top = { bend: 0, blow: strip, num: strip + row, draw: strip + row + 22, drawBend: strip + 2 * row + 22 }
  ctx.clearRect(0, 0, w, hgt)
  ctx.textAlign = 'center'
  ctx.textBaseline = 'middle'
  const lit = h ? litColor(h.state) : ''

  for (let i = 0; i < 10; i++) {
    const x = i * cw, hole = i + 1
    ctx.fillStyle = theme['text-muted']
    ctx.font = `13px ${FONT}`
    ctx.fillText(String(hole), x + cw / 2, top.num + 11)
    for (const breath of ['blow', 'draw'] as const) {
      const y = breath === 'blow' ? top.blow : top.draw
      const reed = (breath === 'blow' ? HARP_BLOW : HARP_DRAW)[i] + off
      const other = (breath === 'blow' ? HARP_DRAW : HARP_BLOW)[i] + off
      const on = h?.hole === hole && h.breath === breath
      ctx.fillStyle = on && h!.bend_semitones === 0 ? lit : theme['surface-raised']
      ctx.fillRect(x + 2, y + 2, cw - 4, row - 4)
      ctx.fillStyle = on && h!.bend_semitones === 0 ? theme['surface-app'] : theme['text-primary']
      ctx.font = `${Math.min(15, cw / 3.2)}px ${FONT}`
      ctx.fillText(noteName(reed), x + cw / 2, y + row / 2)
      if (on && h!.bend_semitones !== 0) {
        ctx.strokeStyle = lit
        ctx.lineWidth = 2
        ctx.strokeRect(x + 3, y + 3, cw - 6, row - 6)
      }
      // Bend slots: one per semitone, outward from the reed's row.
      const depth = reed - other - 1
      const sy = breath === 'blow' ? top.bend : top.drawBend
      for (let b = 1; b <= depth; b++) {
        const bx = x + (cw * b) / (depth + 1)
        const reached = on && -h!.bend_semitones === b
        ctx.fillStyle = reached ? lit : theme['border-subtle']
        ctx.beginPath()
        ctx.arc(bx, sy + strip / 2, reached ? 6 : 4, 0, Math.PI * 2)
        ctx.fill()
      }
    }
  }
}

// --- Guitar fretboard: every place the heard note can be played -------------------------------

const INLAYS = [3, 5, 7, 9, 15, 17, 19]

// High E on top, as in tab. Frets are evenly spaced so the high ones stay readable.
export function drawFretboard(canvas: HTMLCanvasElement, heard: number | null, state: string) {
  const ctx = fit(canvas)
  const { width: w, height: h } = canvas.getBoundingClientRect()
  const nut = 30, foot = 18
  const fw = (w - nut) / GUITAR_FRETS
  const pad = 14
  const gap = (h - foot - 2 * pad) / 5
  const sy = (s: number) => pad + s * gap // s = 0 (string 1) .. 5
  const fx = (f: number) => (f === 0 ? nut / 2 : nut + (f - 0.5) * fw) // middle of the fret space
  ctx.clearRect(0, 0, w, h)

  ctx.fillStyle = theme['surface-raised']
  for (const f of INLAYS) {
    ctx.beginPath(); ctx.arc(fx(f), sy(2.5), 5, 0, Math.PI * 2); ctx.fill()
  }
  for (const y of [sy(1.5), sy(3.5)]) { ctx.beginPath(); ctx.arc(fx(12), y, 5, 0, Math.PI * 2); ctx.fill() }
  ctx.strokeStyle = theme['border-subtle']
  for (let f = 0; f <= GUITAR_FRETS; f++) {
    ctx.lineWidth = f === 0 ? 4 : 1
    ctx.beginPath(); ctx.moveTo(nut + f * fw, sy(0)); ctx.lineTo(nut + f * fw, sy(5)); ctx.stroke()
  }
  ctx.strokeStyle = theme['text-muted']
  ctx.textAlign = 'center'
  ctx.textBaseline = 'middle'
  GUITAR.forEach((_, s) => {
    ctx.lineWidth = 1 + s * 0.35
    ctx.beginPath(); ctx.moveTo(nut, sy(s)); ctx.lineTo(w, sy(s)); ctx.stroke()
  })
  ctx.fillStyle = theme['text-muted']
  ctx.font = `11px ${FONT}`
  for (let f = 0; f <= GUITAR_FRETS; f++) if (f === 0 || INLAYS.includes(f) || f === 12) ctx.fillText(String(f), fx(f), h - foot / 2)

  if (heard === null) return
  const r = Math.min(11, gap / 2 - 1, fw / 2 - 1)
  ctx.font = `bold ${Math.round(r * 0.95)}px ${FONT}`
  GUITAR.forEach((open, s) => {
    const f = heard - open
    if (f < 0 || f > GUITAR_FRETS) return
    ctx.fillStyle = litColor(state)
    ctx.beginPath(); ctx.arc(fx(f), sy(s), r, 0, Math.PI * 2); ctx.fill()
    ctx.fillStyle = theme['surface-app']
    ctx.fillText(NOTE[((heard % 12) + 12) % 12], fx(f), sy(s) + 0.5)
  })
}
