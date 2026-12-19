// What the player plays now, against the part shown: which notes it is, and the trail it leaves on the roll.
import type { Telemetry } from './telemetry'

type Due = { pitch_midi: number; start_sec: number; duration_sec: number }
export type Right = 'yes' | 'octave' | 'no'  // octave: the right note, but octaves away
export type Band = { p: number; from: number; to: number; right: Right }
export type Trail = { bands: Band[]; line: [number, number][]; t: number }  // line: the pitch as it was sung or bent, [song time, MIDI]
export const noTrail = (): Trail => ({ bands: [], line: [], t: -Infinity })

const SLACK = 0.12  // a note counts for the one due this near to it

/** The notes sounding now, as MIDI numbers with fractions; from keys held down or the microphone. */
export function heardNow(t: Telemetry | null, input: 'midi' | 'audio'): number[] {
  if (!t) return []
  if (input === 'midi') return t.active_midi_notes.map((n) => n.note)
  const a = t.audio_input
  return a?.pitched && a.settled !== false && a.midi_float !== null ? [a.midi_float] : []
}

/** Without the notes the analysis was less sure of than [least]; what you corrected stays. */
export const surer = <N extends { confidence: number; source: string }>(notes: N[], least: number) =>
  least ? notes.filter((n) => n.source === 'human_edit' || n.confidence >= least) : notes

export const dueAt = (notes: Due[], t: number) =>
  notes.filter((n) => n.start_sec - SLACK <= t && t <= n.start_sec + n.duration_sec + SLACK).map((n) => n.pitch_midi)

export const judge = (p: number, due: number[]): Right =>
  due.includes(p) ? 'yes' : due.some((d) => (d - p) % 12 === 0) ? 'octave' : 'no'

/** Adds what sounds at song time [t]. Going back in time (a loop, or Play again) starts a new trail. */
export function extend(trail: Trail, heard: number[], t: number, notes: Due[]) {
  if (t < trail.t - 0.3) { trail.bands = []; trail.line = [] }
  trail.t = t
  const due = heard.length ? dueAt(notes, t) : []
  for (const m of heard) {
    const p = Math.round(m), right = judge(p, due)
    const last = trail.bands.findLast((b) => b.p === p)
    if (last && last.right === right && t - last.to < 0.1) last.to = t
    else trail.bands.push({ p, from: t, to: t, right })
    if (!Number.isInteger(m)) trail.line.push([t, m])
  }
}

/** The note in words, with where to go from it if another is due. */
export function advice(p: number, due: number[], name: (p: number) => string): string {
  if (!due.length) return name(p)
  const d = due.reduce((a, b) => (Math.abs(b - p) < Math.abs(a - p) ? b : a))
  if (d === p) return `${name(p)} ✓`
  const right = judge(p, due) === 'octave' ? due.find((x) => (x - p) % 12 === 0)! : null
  if (right === null) return `${name(p)} ${d > p ? '↑' : '↓'} ${name(d)}`
  const n = Math.abs(right - p) / 12
  return `${name(p)}, ${n === 1 ? 'an octave' : `${n} octaves`} ${right > p ? 'low' : 'high'}`
}
