// Instrument profiles, mirroring core/instruments.py: how a note is heard and written.
import type { Harmonica, InstrumentKind } from './telemetry'

export const NOTE = ['C', 'C♯', 'D', 'E♭', 'E', 'F', 'F♯', 'G', 'A♭', 'A', 'B♭', 'B']
export const noteName = (midi: number) => `${NOTE[((midi % 12) + 12) % 12]}${Math.floor(midi / 12) - 1}`

export const HARP_KEYS = ['G', 'Ab', 'A', 'Bb', 'B', 'C', 'Db', 'D', 'Eb', 'E', 'F', 'F#']
export const GUITAR = [64, 59, 55, 50, 45, 40] // string 1 (high E) to 6
export const GUITAR_FRETS = 19

// Richter layout of a C harp, holes 1..10 (core/harmonica.py); other keys shift by harpOffset.
export const HARP_BLOW = [60, 64, 67, 72, 76, 79, 84, 88, 91, 96]
export const HARP_DRAW = [62, 67, 71, 74, 77, 81, 83, 86, 89, 93]
export const harpOffset = (key: string) => HARP_KEYS.indexOf(key) - 5 // G is 5 below C ... F# 6 above
// 12-hole chromatic in C, slide out; the slide pushed in plays a semitone up.
export const CHROM_BLOW = [60, 64, 67, 72, 72, 76, 79, 84, 84, 88, 91, 96]
export const CHROM_DRAW = [62, 65, 69, 71, 74, 77, 81, 83, 86, 89, 93, 95]

// Which harmonica (core/instruments.py HARPS). The plain Richter unless the player chooses.
export type HarpLayout = 'richter' | 'overblow' | 'chromatic'
export const HARP_LAYOUTS: { layout: HarpLayout; label: string }[] = [
  { layout: 'richter', label: 'Diatonic' },
  { layout: 'overblow', label: 'Diatonic with overblows' },
  { layout: 'chromatic', label: 'Chromatic, 12 holes' },
]

export type Profile = {
  kind: InstrumentKind
  label: string
  input: 'midi' | 'audio'
  hint: string // what to do to see the live view
}

export const PROFILES: Profile[] = [
  { kind: 'keyboard', label: 'Piano or keyboard (MIDI)', input: 'midi', hint: 'Play a key' },
  { kind: 'piano', label: 'Piano or keyboard (microphone)', input: 'audio', hint: 'Play one note at a time' },
  { kind: 'guitar', label: 'Guitar', input: 'audio', hint: 'Play a single note' },
  { kind: 'harmonica', label: 'Harmonica', input: 'audio', hint: 'Play a note' },
  { kind: 'chords', label: 'Chords on guitar or piano (mic)', input: 'audio', hint: 'Strum or hold a chord' },
  { kind: 'voice', label: 'Voice', input: 'audio', hint: 'Sing a note' },
  { kind: 'melodic', label: 'Other single-note instrument', input: 'audio', hint: 'Play a note' },
]
export const profile = (kind: InstrumentKind) => PROFILES.find((p) => p.kind === kind)!

// Harmonica tab: '-' marks a draw, one apostrophe per semitone of bend (-3'' = hole 3 draw, whole-step bend),
// o an overblow or overdraw (4o, -8o), + the chromatic's slide pushed in (-4+).
export const harpTab = (h: Pick<Harmonica, 'breath' | 'hole' | 'bend_semitones'>, layout: HarpLayout = 'richter') =>
  `${h.breath === 'draw' ? '−' : ''}${h.hole}${"'".repeat(Math.max(0, -h.bend_semitones))}${h.bend_semitones > 0 ? layout === 'chromatic' ? '+' : 'o' : ''}`

// Guitar positions for a pitch, as string:fret, high string first.
export const guitarPositions = (midi: number) =>
  GUITAR.map((open, i) => [i + 1, midi - open]).filter(([, f]) => f >= 0 && f <= GUITAR_FRETS).map(([s, f]) => `${s}:${f}`)

// A chord name for held MIDI notes, when they form a common triad or seventh.
const CHORDS: [number[], string][] = [
  [[0, 4, 7], ''], [[0, 3, 7], 'm'], [[0, 3, 6], 'dim'], [[0, 4, 8], 'aug'], [[0, 5, 7], 'sus4'], [[0, 2, 7], 'sus2'],
  [[0, 4, 7, 10], '7'], [[0, 4, 7, 11], 'maj7'], [[0, 3, 7, 10], 'm7'], [[0, 3, 6, 10], 'm7♭5'], [[0, 3, 6, 9], 'dim7'],
]
export function chordName(notes: number[]): string | null {
  const pcs = [...new Set(notes.map((n) => n % 12))].sort((a, b) => a - b)
  if (pcs.length < 3) return null
  for (const root of pcs) {
    const shape = pcs.map((p) => (p - root + 12) % 12).sort((a, b) => a - b)
    const hit = CHORDS.find(([c]) => c.length === shape.length && c.every((v, i) => v === shape[i]))
    if (hit) {
      const bass = Math.min(...notes) % 12
      return `${NOTE[root]}${hit[1]}${bass !== root ? `/${NOTE[bass]}` : ''}`
    }
  }
  return null
}

// The usual tab for a pitch on a Richter harp: an unbent reed if one sounds it (the lowest hole,
// draw before blow within a hole), else a bend. Null if the harp can't play it without overblows.
export type HarpSpot = { hole: number; breath: 'blow' | 'draw'; bend: number }  // bend: 0, -1..-3, or +1 (overblow, slide in)

// Where a pitch sits on a Richter harp: the natural reed first (draw before blow where both
// sound it, as players do for 2 draw / 3 blow), else a bend, else an overblow if the layout has them.
// On the chromatic: the lower hole, slide out first.
export function harpSpot(midi: number, key: string, layout: HarpLayout = 'richter'): HarpSpot | null {
  const off = harpOffset(key)
  if (layout === 'chromatic') {
    for (const slide of [0, 1])
      for (let i = 0; i < 12; i++) {
        if (CHROM_BLOW[i] + off + slide === midi) return { hole: i + 1, breath: 'blow', bend: slide }
        if (CHROM_DRAW[i] + off + slide === midi) return { hole: i + 1, breath: 'draw', bend: slide }
      }
    return null
  }
  for (let i = 0; i < 10; i++) {
    if (HARP_DRAW[i] + off === midi) return { hole: i + 1, breath: 'draw', bend: 0 }
    if (HARP_BLOW[i] + off === midi) return { hole: i + 1, breath: 'blow', bend: 0 }
  }
  for (let i = 0; i < 10; i++) {
    const b = HARP_BLOW[i] + off, d = HARP_DRAW[i] + off
    if (d > b && midi > b && midi < d) return { hole: i + 1, breath: 'draw', bend: midi - d }
    if (b > d && midi > d && midi < b) return { hole: i + 1, breath: 'blow', bend: midi - b }
    // The lower reed overblows to a semitone above the higher one; holes 2 and 3 have none.
    if (layout === 'overblow' && i !== 1 && i !== 2 && midi === Math.max(b, d) + 1)
      return { hole: i + 1, breath: d > b ? 'blow' : 'draw', bend: 1 }
  }
  return null
}

export function harpTabFor(midi: number, key: string, layout: HarpLayout = 'richter'): string | null {
  const s = harpSpot(midi, key, layout)
  return s && harpTab({ hole: s.hole, breath: s.breath, bend_semitones: s.bend }, layout)
}

// The tab positions a part expects, for the engine's guided resolution: the note's own
// harmonica instrument_meta when it has one, else where its pitch sits on the harp.
export function harpExpected(notes: { pitch_midi: number; start_sec: number; duration_sec: number; instrument_meta?: unknown }[],
                             key: string, layout: HarpLayout = 'richter') {
  return notes.flatMap((n) => {
    const m = n.instrument_meta as { hole?: number; breath?: string; bend_semitones?: number | null } | null | undefined
    const s = m?.hole && (m.breath === 'blow' || m.breath === 'draw')
      ? { hole: m.hole, breath: m.breath, bend: m.bend_semitones ?? 0 } : harpSpot(n.pitch_midi, key, layout)
    return s ? [{ start_sec: n.start_sec, end_sec: n.start_sec + n.duration_sec, ...s }] : []
  })
}

// The position nearest the nut for a pitch on a standard-tuned guitar, as [string, fret].
export function guitarSpot(midi: number): [number, number] | null {
  let best: [number, number] | null = null
  GUITAR.forEach((open, i) => {
    const f = midi - open
    if (f >= 0 && f <= GUITAR_FRETS && (!best || f < best[1])) best = [i + 1, f]
  })
  return best
}

// The notes of a UMDS chord, from its root in the octave of middle C upwards.
const TONES: [string, number[]][] = [  // first match wins
  ['min7b5', [0, 3, 6, 10]], ['dim7', [0, 3, 6, 9]], ['dim', [0, 3, 6]], ['min7', [0, 3, 7, 10]], ['minmaj7', [0, 3, 7, 11]],
  ['min', [0, 3, 7]], ['maj7', [0, 4, 7, 11]], ['maj', [0, 4, 7]], ['aug', [0, 4, 8]], ['sus2', [0, 2, 7]], ['sus4', [0, 5, 7]],
  ['7', [0, 4, 7, 10]], ['5', [0, 7]],
]
export function chordTones(c: { root: string; quality: string }): number[] {
  const root = 60 + ((LETTER_PC[c.root[0]] + (c.root[1] === '#' ? 1 : c.root[1] === 'b' ? -1 : 0) + 12) % 12)
  return (TONES.find(([q]) => c.quality.startsWith(q))?.[1] ?? [0, 4, 7]).map((t) => root + t)
}
const LETTER_PC: Record<string, number> = { C: 0, D: 2, E: 4, F: 5, G: 7, A: 9, B: 11 }
export const prettyChord = (symbol: string) => symbol.replace(/^([A-G])#/, '$1♯').replace(/^([A-G])b/, '$1♭')

// A chord symbol as UMDS wants it: "Am7/G" -> root A, quality min7, bass G. Null if unreadable.
export function parseChord(symbol: string): { root: string; quality: string; bass: string | null } | null {
  const m = symbol.trim().match(/^([A-G][#b]?)([^/]*)(?:\/([A-G][#b]?))?$/)
  if (!m) return null
  const rest = m[2]
  const quality = rest === '' ? 'maj' : rest === 'm' ? 'min' : /^m(?!aj)/.test(rest) ? `min${rest.slice(1)}` : rest
  return { root: m[1], quality, bass: m[3] ?? null }
}
