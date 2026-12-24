// Song study and arrangement editor (spec §6.1.2), laid out like a DAW's arrange window: track
// headers on the left; lanes for the recording, sections, chords, a piano roll and tablature;
// a loop brace dragged on the ruler; a playhead that follows the jam; and an inspector for the
// selection. Fixes are saved through PATCH, which marks the part human_verified. Anything nobody
// touched keeps its confidence and source; anything edited becomes "human_edit" at confidence 1.
import { useEffect, useMemo, useRef, useState, type ReactNode, type RefObject } from 'react'
import { api } from './api'
import { openMenu, useCommands } from './commands'
import type { Instrument } from './App'
import { chordTones, guitarSpot, harpTabFor, noteName, parseChord, prettyChord, profile } from './instrument'
import { advice, dueAt, extend, heardNow, judge, noTrail, surer, type Right } from './live'
import { jamSongTime, type Telemetry } from './telemetry'
import { partColor, partSwatch, theme, useThemeVersion } from './theme'

export type Note = { note_id: string; pitch_midi: number; start_sec: number; duration_sec: number; cents_offset: number;
                     confidence: number; source: string; velocity?: number | null; pitch_contour?: unknown[] | null;
                     instrument_meta?: unknown | null }
type Alt = { symbol: string; confidence: number; source: string }
export type Chord = { chord_id: string; symbol: string; root: string; quality: string; bass?: string | null; start_sec: number;
                      end_sec: number; confidence: number; source: string; alternatives?: Alt[] }
export type Section = { section_id: string; label: string; start_sec: number; end_sec: number; confidence: number; source: string }
export type Beat = { time_sec: number; beat_number: number; is_downbeat: boolean }
export type PartTrack = { track_id: string; role: string; instrument: string; provenance: string; algorithm?: string | null;
                          notes: Note[]; chords: Chord[]; sections: Section[] }
export type Mark = 'hit' | 'early' | 'late' | 'missed'
export type Loop = { from: number; to: number }  // to = 0: from here to the end

type Draft = Pick<PartTrack, 'notes' | 'chords' | 'sections'>
type Sel = { kind: 'note' | 'chord' | 'section'; id: string } | null
type Step = { d: Draft; what: string }  // the draft before a change, and what the change was

const HEAD = 156, KEYS = 34, RULER = 26, WAVE = 60, SECTIONS = 26, CHORDS = 30
const SNAPS: Record<string, number> = { Auto: -1, Beat: 1, '1/8': 2, '1/16': 4, Off: 0 }  // subdivisions of a beat; Auto by zoom
const EDITED = { source: 'human_edit', confidence: 1 }
const FONT = '"Atkinson Hyperlegible", system-ui, sans-serif'
const clock = (s: number) => `${Math.floor(s / 60)}:${(s % 60).toFixed(1).padStart(4, '0')}`
const BLACK = [1, 3, 6, 8, 10]
let nextId = 0
const newId = (prefix: string) => `${prefix}_edit_${Date.now().toString(36)}_${nextId++}`
const pick = (t: PartTrack): Draft => ({ notes: t.notes, chords: t.chords, sections: t.sections })
// Unsaved edits are kept in the browser per part, and only reapplied to the same saved part.
const sig = (d: Draft) => { const j = JSON.stringify(d); let h = 5381; for (let i = 0; i < j.length; i++) h = (h * 33 + j.charCodeAt(i)) | 0; return `${j.length}.${h}` }
const keptDraft = (key: string, base: string): Draft | null => {
  try {
    const k = JSON.parse(localStorage.getItem(key) ?? 'null') as { base: string; draft: Draft } | null
    return k && k.base === base ? k.draft : null
  } catch { return null }
}
const KEPT = 'Edits kept in this browser'
const SOURCE: Record<string, string> = { chordino_nnls: 'Chordino', f0craft_chroma_viterbi: 'chroma templates',
  human_edit: 'you', basic_pitch_icassp_2022: 'Basic Pitch', f0craft_novelty_sections: 'novelty analysis' }
const sourceName = (s: string) => SOURCE[s] ?? s

export default function Arrangement({ songId, part, partLabel, readOnly, editing, setEditing, playing, hide, setHide, bpm, beats, duration, instrument, hasAudio,
                                      loop, setLoop, latest, playheadKind, marks, toolbar, onSaved, playFrom, exportMidi }: {
  songId: string
  part: PartTrack
  partLabel: string
  readOnly: boolean        // a drill: shown, not edited
  editing: boolean         // else practising: nothing here changes by a click, and the tools for it are away
  setEditing: (e: boolean) => void
  playing: boolean
  hide: number             // notes less sure than this are hidden: not shown, played or judged
  setHide: (least: number) => void
  bpm: number | null
  beats: Beat[]            // the song's detected beats, if any: bars are drawn where they fell
  duration: number
  instrument: Instrument
  hasAudio: boolean
  loop: Loop
  setLoop: (l: Loop) => void
  latest: RefObject<Telemetry | null>
  playheadKind: 'song' | 'drill'
  marks: Map<string, Mark> | null  // the selected take, note by note
  toolbar: ReactNode       // the part picker, from the studio
  onSaved: () => void
  playFrom: (sec: number) => void
  exportMidi: (from: number, to: number) => void  // this part between two places
}) {
  const locked = readOnly || !editing
  const draftKey = `f0craft.draft.${songId}.${part.track_id}`
  const base = useMemo(() => sig(pick(part)), [part])  // what the part is, as saved
  const [draft, setDraft] = useState<Draft>(() => keptDraft(draftKey, base) ?? pick(part))
  const [undo, setUndo] = useState<Step[]>(() => keptDraft(draftKey, base) ? [{ d: pick(part), what: KEPT }] : [])
  const [redo, setRedo] = useState<Step[]>([])
  const [sel, setSel] = useState<Sel>(null)
  const [picked, setPicked] = useState<string[]>([])  // selected notes: the one in sel and any shift-clicked or boxed
  const [ghost, setGhost] = useState<{ t: number; p: number } | null>(null)  // where a double-click would add a note
  const [box, setBox] = useState<{ x0: number; y0: number; x1: number; y1: number } | null>(null)
  const [pps, setPps] = useState(80)  // pixels per second
  const [snapName, setSnapName] = useState('Auto')
  const [follow, setFollow] = useState(true)
  const [followLost, setFollowLost] = useState(false)  // turned off by scrolling away while playing
  const [status, setStatus] = useState('')
  const [tabNames, setTabNames] = useState(() => localStorage.getItem('f0craft.tabNames') !== '0')  // holes or frets on the notes, not their names
  const [peaks, setPeaks] = useState<{ per_sec: number; peaks: number[] } | null>(null)
  const [view, setView] = useState({ w: 800, h: 400, x: 0, y: 0 })  // visible size and scroll: only that is drawn
  const canvas = useRef<HTMLCanvasElement>(null)
  const scroller = useRef<HTMLDivElement>(null)
  const playhead = useRef<HTMLDivElement>(null)
  const liveCanvas = useRef<HTMLCanvasElement>(null)  // what is being played, over the roll
  const trail = useRef(noTrail())
  const lastHeard = useRef<{ notes: number[]; at: number }>({ notes: [], at: 0 })
  const drag = useRef<{ id: string; mode: 'move' | 'resize'; x: number; y: number; origs: Note[]; before: Draft; what: string
                         from: string[]; clicked: string } | null>(null)
  const brace = useRef<{ t: number; x: number } | null>(null)
  const marquee = useRef<{ x: number; y: number; base: string[] } | null>(null)
  const autoX = useRef(0)  // the scroll position last set by following or zooming, to tell it from the user's
  useThemeVersion()  // redraw in the new colours when the theme changes
  const hue = partSwatch(part.instrument, part.track_id)

  const shownBase = useRef(base)
  useEffect(() => {  // the part changed (saved, say): start from it, with any edits kept for it
    if (shownBase.current === base) return
    shownBase.current = base
    const kept = keptDraft(draftKey, base)
    setDraft(kept ?? pick(part)); setUndo(kept ? [{ d: pick(part), what: KEPT }] : []); setRedo([]); setSel(null); setPicked([])
  }, [base])
  useEffect(() => {  // after a pause, not on every step of a drag
    const t = setTimeout(() => {
      try {
        if (undo.length) localStorage.setItem(draftKey, JSON.stringify({ base, draft }))
        else localStorage.removeItem(draftKey)
      } catch { /* storage full: the edits stay in this tab only */ }
    }, 400)
    return () => clearTimeout(t)
  }, [draft, undo.length, base, draftKey])
  const dirty = undo.length > 0 && !readOnly
  useEffect(() => {
    if (!dirty) return
    const warn = (e: BeforeUnloadEvent) => e.preventDefault()
    window.addEventListener('beforeunload', warn)
    return () => window.removeEventListener('beforeunload', warn)
  }, [dirty])
  useEffect(() => {
    setPeaks(null)
    if (hasAudio && !readOnly) api<{ per_sec: number; peaks: number[] }>(`/songs/${songId}/peaks`).then(setPeaks, () => {})
  }, [songId, hasAudio, readOnly])
  const measure = () => {
    const el = scroller.current
    if (el) setView({ w: el.clientWidth, h: el.clientHeight, x: el.scrollLeft, y: el.scrollTop })
  }
  useEffect(() => {
    const el = scroller.current
    if (!el) return
    const ro = new ResizeObserver(measure)
    ro.observe(el)
    return () => ro.disconnect()
  }, [])

  // --- geometry --------------------------------------------------------------------------------
  const sure = useMemo(() => surer(draft.notes, hide), [draft.notes, hide])
  const isHidden = (n: Note) => hide > 0 && n.source !== 'human_edit' && n.confidence < hide
  // The surest note always stays; a score or a MIDI file has nothing to hide.
  const found = draft.notes.filter((n) => n.source !== 'human_edit').map((n) => n.confidence)
  const canHide = !readOnly && found.some((c) => c < 0.99)
  const pitches = (locked ? sure : draft.notes).map((n) => n.pitch_midi)
  const lo = (pitches.length ? Math.min(...pitches) : 60) - 3
  const hi = Math.max(lo + 18, (pitches.length ? Math.max(...pitches) : 72) + 3)
  const wave = peaks ? WAVE : 0
  const lanes = readOnly ? 0 : 1  // a drill has no sections or chords
  const secTop = RULER + wave, chordTop = secTop + SECTIONS * lanes, topH = chordTop + CHORDS * lanes
  const tab = instrument.kind === 'harmonica' ? 30 : instrument.kind === 'guitar' ? 74 : 0
  // Rows grow when there is room, up to 24 pixels, to be read from an instrument.
  const ROW = Math.max(14, Math.min(24, Math.floor((view.h - topH - tab) / (hi - lo + 1))))
  const rollH = (hi - lo + 1) * ROW
  const tabTop = Math.min(topH + rollH - view.y, view.h - tab)  // the tablature stays in view
  const end = Math.max(duration, ...draft.notes.map((n) => n.start_sec + n.duration_sec), ...draft.chords.map((c) => c.end_sec), 4) + 2
  const contentW = HEAD + end * pps, contentH = topH + rollH + tab
  const X = (t: number) => HEAD + t * pps - view.x
  const T = (px: number) => (px - HEAD + view.x) / pps
  const Y = (p: number) => topH + (hi - p) * ROW - view.y
  const tabOf = (p: number) => instrument.kind === 'harmonica' ? harpTabFor(p, instrument.key, instrument.layout) : guitarSpot(p)?.join(':') ?? null
  const nameOf = (p: number) => tab && tabNames ? tabOf(p) ?? `× ${noteName(p)}` : noteName(p)
  const beatLen = bpm ? 60 / bpm : 0
  const beatSec = beatLen || (beats.length > 1 ? (beats[beats.length - 1].time_sec - beats[0].time_sec) / (beats.length - 1) : 0.5)
  // Auto: sixteenths when a beat is wide on screen, eighths, else whole beats.
  const div = SNAPS[snapName] < 0 ? (beatSec * pps >= 96 ? 4 : beatSec * pps >= 48 ? 2 : 1) : SNAPS[snapName]

  // Snap to beats (or their eighths/sixteenths) where they were detected, else to the tempo grid.
  // Alt held (free) places it exactly.
  const snap = (t: number, free = false) => {
    if (!div || free) return Math.max(0, Math.round(t * 1000) / 1000)
    if (beats.length > 1) {
      let i = beats.findIndex((b) => b.time_sec > t) - 1
      if (i < 0) i = t < beats[0].time_sec ? 0 : beats.length - 2
      const a = beats[i].time_sec, b = beats[Math.min(i + 1, beats.length - 1)].time_sec
      const step = Math.max(1e-3, (b - a) / div)
      return Math.max(0, a + Math.round((t - a) / step) * step)
    }
    const step = beatLen ? beatLen / div : 0.05
    return Math.max(0, Math.round(t / step) * step)
  }
  const gridStep = () => beatSec / (div || 4)

  const change = (next: Draft, what: string, before = draft) => {
    setUndo((u) => [...u.slice(-99), { d: before, what }])
    setRedo([])
    setDraft(next)
    setStatus('')
  }
  // Steps back or forward through the history, k at a time.
  const backN = (k: number) => {
    const u = [...undo], r = [...redo]
    let d = draft
    for (let i = 0; i < k && u.length; i++) { const e = u.pop()!; r.push({ d, what: e.what }); d = e.d }
    setUndo(u); setRedo(r); setDraft(d)
  }
  const fwdN = (k: number) => {
    const u = [...undo], r = [...redo]
    let d = draft
    for (let i = 0; i < k && r.length; i++) { const e = r.pop()!; u.push({ d, what: e.what }); d = e.d }
    setUndo(u); setRedo(r); setDraft(d)
  }
  const back = () => backN(1), fwd = () => fwdN(1)
  const editNote = (n: Note, patch: Partial<Note>): Note => {
    const repitched = patch.pitch_midi !== undefined && patch.pitch_midi !== n.pitch_midi
    // A new pitch makes the measured cents, contour and harp/guitar position wrong: drop them.
    return { ...n, ...patch, ...EDITED, ...(repitched ? { cents_offset: 0, pitch_contour: null, instrument_meta: null } : {}) }
  }
  const noteWhat = (patch: Partial<Note>, n = 1) => {
    const what = patch.pitch_midi !== undefined ? 'Change pitch' : patch.start_sec !== undefined ? 'Move' : patch.duration_sec !== undefined ? 'Change length' : 'Change velocity'
    return n > 1 ? `${what}, ${n} notes` : what === 'Move' ? 'Move note' : what
  }
  const setNote = (id: string, patch: Partial<Note>) =>
    change({ ...draft, notes: draft.notes.map((m) => (m.note_id === id ? editNote(m, patch) : m)) }, noteWhat(patch))
  const setChord = (id: string, patch: Partial<Chord>) =>
    change({ ...draft, chords: draft.chords.map((c) => (c.chord_id === id ? { ...c, ...patch, ...EDITED } : c)) }, `Chord to ${patch.symbol}`)
  const setSection = (id: string, patch: Partial<Section>) =>
    change({ ...draft, sections: draft.sections.map((s) => (s.section_id === id ? { ...s, ...patch, ...EDITED } : s)) }, 'Rename section')
  const choose = (ids: string[], primary = ids[ids.length - 1]) => { setPicked(ids); setSel(primary ? { kind: 'note', id: primary } : null) }

  useEffect(() => { if (locked) choose([]) }, [locked])

  // --- drawing ---------------------------------------------------------------------------------
  useEffect(() => {
    const c = canvas.current
    if (!c) return
    const w = view.w, h = view.h  // the whole visible area: lanes run on past the end of the song
    const dpr = window.devicePixelRatio || 1
    c.width = w * dpr
    c.height = h * dpr
    c.style.width = `${w}px`
    c.style.height = `${h}px`
    const ctx = c.getContext('2d')!
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0)
    const noteFont = `bold ${Math.min(15, ROW - 2)}px ${FONT}`
    ctx.font = `12px ${FONT}`
    ctx.textBaseline = 'middle'
    const col = { lane: theme['surface-lane'], panel: theme['surface-panel'], head: theme['surface-raised'], line: theme['border-subtle'],
                  strong: theme['border-strong'], ink: theme['text-primary'], muted: theme['text-muted'], select: theme['accent-select'],
                  early: theme['take-early'], late: theme['take-late'], wave: theme['wave'], loop: theme['loop-region'],
                  bar: theme['grid-bar'], beat: theme['grid-beat'], sub: theme['grid-sub'], shade: theme['grid-shade'],
                  onNote: theme['key-label'], error: theme['text-error'],
                  note: partColor(hue), noteTint: partColor(hue, 'tint') }
    const t0 = T(HEAD), t1 = T(w)
    const inView = (a: number, b: number) => b >= t0 && a <= t1

    // Bars and beats where they were detected, else a tempo grid, else seconds.
    // Bars brighter than beats, beats than subdivisions (shown once a beat is 48px wide), and
    // every other bar shaded so the place is kept when zoomed out (THEMING §2).
    const grid = (yTop: number, yBot: number) => {
      const times: [number, boolean][] = beats.length
        ? beats.filter((b) => b.time_sec >= t0 - 4 && b.time_sec <= t1 + 4).map((b) => [b.time_sec, b.is_downbeat])
        : Array.from({ length: Math.max(0, Math.ceil((t1 - t0) / (beatLen || 1)) + 2) }, (_, k) => {
            const i = Math.max(0, Math.floor(t0 / (beatLen || 1))) + k
            return [i * (beatLen || 1), beatLen ? i % 4 === 0 : true] as [number, boolean]
          })
      const xs = (t: number) => Math.round(X(t))
      let barNo = beats.length ? beats.filter((b) => b.time_sec < (times[0]?.[0] ?? 0) && b.is_downbeat).length : 0
      times.forEach(([t, down], i) => {
        if (down) barNo++
        const next = times[i + 1]?.[0]
        if (down && barNo % 2 === 0) {
          const end = times.slice(i + 1).find(([, d]) => d)?.[0] ?? t1
          ctx.fillStyle = col.shade; ctx.fillRect(Math.max(HEAD, xs(t)), yTop, Math.max(0, xs(end) - Math.max(HEAD, xs(t))), yBot - yTop)
        }
        if (next !== undefined && (next - t) * pps >= 48) {
          ctx.fillStyle = col.sub
          for (let k = 1; k < 4; k++) { const x = xs(t + ((next - t) * k) / 4); if (x >= HEAD && x <= w) ctx.fillRect(x, yTop, 1, yBot - yTop) }
        }
        const x = xs(t)
        if (x < HEAD || x > w) return
        ctx.fillStyle = down ? col.bar : col.beat
        ctx.fillRect(x, yTop, 1, yBot - yTop)
      })
    }
    const round = (x: number, y: number, ww: number, hh: number, r = 3) => {
      ctx.beginPath(); ctx.roundRect(x, y, Math.max(2, ww), hh, Math.min(r, ww / 2)); ctx.fill()
    }
    const label = (text: string, x0: number, x1: number, y: number, color: string) => {
      ctx.save(); ctx.beginPath(); ctx.rect(x0, y - 10, x1 - x0, 20); ctx.clip()
      ctx.fillStyle = color; ctx.fillText(text, Math.max(x0, HEAD) + 6, y); ctx.restore()
    }

    ctx.fillStyle = col.lane
    ctx.fillRect(0, 0, w, h)

    // Piano roll and tablature, under the fixed top lanes.
    ctx.save()
    ctx.beginPath(); ctx.rect(HEAD, topH, w - HEAD, h - topH); ctx.clip()
    for (let p = lo; p <= hi; p++) {
      if (BLACK.includes(p % 12)) { ctx.fillStyle = theme['row-black']; ctx.fillRect(HEAD, Y(p), w - HEAD, ROW) }
      if (p % 12 === 0) { ctx.fillStyle = col.beat; ctx.fillRect(HEAD, Y(p) + ROW - 1, w - HEAD, 1) }
    }
    grid(topH, h)
    ctx.font = noteFont
    for (const n of locked ? sure : draft.notes) {
      if (!inView(n.start_sec, n.start_sec + n.duration_sec)) continue
      const hidden = isHidden(n)  // faint while editing
      const x0 = X(n.start_sec), ww = Math.max(4, n.duration_sec * pps - 1), y = Y(n.pitch_midi)
      if (y < topH - ROW || y > h) continue
      const mark = marks?.get(n.note_id)
      const edited = n.source === 'human_edit'
      // The part's colour (a note is one row, so all header: THEMING's darker body would fall
      // under 3:1 on the lane); paler where the analysis was less sure. Your own notes are solid
      // with a pale line along the top.
      ctx.globalAlpha = hidden ? 0.15 : mark === 'missed' ? 0.3 : edited ? 1 : 0.4 + 0.6 * n.confidence
      ctx.fillStyle = col.note
      round(x0, y + 1, ww, ROW - 2)
      if (edited) { ctx.fillStyle = col.noteTint; ctx.fillRect(x0 + 1, y + 1, Math.max(2, ww - 2), 2) }
      ctx.globalAlpha = 1
      if (mark === 'missed') {
        ctx.strokeStyle = col.late; ctx.lineWidth = 1.5; ctx.setLineDash([3, 2])
        ctx.strokeRect(x0 + 0.5, y + 1.5, ww - 1, ROW - 3); ctx.setLineDash([])
      } else if (mark === 'early' || mark === 'late') {  // a tick before the note (early) or after it (late)
        ctx.fillStyle = mark === 'early' ? col.early : col.late
        ctx.fillRect(mark === 'early' ? x0 - 3 : x0 + ww, y + 2, 3, ROW - 4)
      }
      if (sel?.id === n.note_id || picked.includes(n.note_id)) { ctx.strokeStyle = col.select; ctx.lineWidth = 2; ctx.strokeRect(x0 - 1, y, ww + 2, ROW) }
      const name = nameOf(n.pitch_midi)
      if (!hidden && ctx.measureText(name).width + 8 <= ww) label(name, x0 - 2, x0 + ww, y + ROW / 2 + 0.5, col.onNote)
    }
    ctx.font = `12px ${FONT}`
    if (ghost) {  // where a double-click adds a note
      ctx.strokeStyle = col.select; ctx.lineWidth = 1; ctx.setLineDash([3, 3])
      ctx.strokeRect(X(ghost.t) + 0.5, Y(ghost.p) + 1.5, Math.max(4, beatSec * pps - 1), ROW - 3); ctx.setLineDash([])
    }
    if (box) {
      ctx.fillStyle = theme['accent-select-soft']; ctx.strokeStyle = col.select; ctx.lineWidth = 1
      const bx = Math.min(box.x0, box.x1), by = Math.min(box.y0, box.y1), bw = Math.abs(box.x1 - box.x0), bh = Math.abs(box.y1 - box.y0)
      ctx.fillRect(bx, by, bw, bh); ctx.strokeRect(bx + 0.5, by + 0.5, bw, bh)
    }
    if (tab) {
      ctx.fillStyle = col.panel; ctx.fillRect(HEAD, tabTop, w - HEAD, tab)
      ctx.fillStyle = col.line; ctx.fillRect(HEAD, tabTop, w - HEAD, 1)
      if (instrument.kind === 'harmonica') {
        ctx.font = `bold 13px ${FONT}`
        for (const n of sure) {
          if (!inView(n.start_sec, n.start_sec)) continue
          const t = harpTabFor(n.pitch_midi, instrument.key, instrument.layout)
          ctx.fillStyle = t ? col.ink : col.error
          ctx.fillText(t ?? '×', X(n.start_sec), tabTop + tab / 2)
        }
      } else {
        const gap = (tab - 16) / 5
        ctx.fillStyle = col.line
        for (let s = 0; s < 6; s++) ctx.fillRect(HEAD, tabTop + 8 + s * gap, w - HEAD, 1)
        ctx.font = `bold 11px ${FONT}`; ctx.textAlign = 'center'
        for (const n of sure) {
          if (!inView(n.start_sec, n.start_sec)) continue
          const spot = guitarSpot(n.pitch_midi)
          if (!spot) continue
          const [s, f] = spot, y = tabTop + 8 + (s - 1) * gap, x = X(n.start_sec) + 5
          ctx.fillStyle = col.panel; ctx.fillRect(x - 7, y - 6, 14, 12)
          ctx.fillStyle = col.ink; ctx.fillText(String(f), x, y + 0.5)
        }
        ctx.textAlign = 'left'
      }
      ctx.font = `12px ${FONT}`
    }
    ctx.restore()

    // Fixed lanes: ruler, recording, sections, chords.
    ctx.fillStyle = col.panel; ctx.fillRect(HEAD, 0, w - HEAD, topH)
    grid(RULER, topH)
    if (peaks) {
      ctx.fillStyle = col.wave
      const mid = RULER + WAVE / 2
      for (let px = HEAD; px < w; px++) {
        const a = Math.floor(T(px) * peaks.per_sec), b = Math.max(a + 1, Math.floor(T(px + 1) * peaks.per_sec))
        let v = 0
        for (let i = Math.max(0, a); i < b && i < peaks.peaks.length; i++) v = Math.max(v, peaks.peaks[i])
        const hh = Math.max(1, v * (WAVE - 10))
        ctx.fillRect(px, mid - hh / 2, 1, hh)
      }
    }
    draft.sections.forEach((s, i) => {
      if (!inView(s.start_sec, s.end_sec)) return
      ctx.fillStyle = i % 2 ? col.head : col.line
      round(X(s.start_sec) + 1, secTop + 3, X(s.end_sec) - X(s.start_sec) - 2, SECTIONS - 6)
      if (sel?.id === s.section_id) { ctx.strokeStyle = col.select; ctx.lineWidth = 2; ctx.strokeRect(X(s.start_sec), secTop + 2, X(s.end_sec) - X(s.start_sec), SECTIONS - 4) }
      label(s.label || 'section', X(s.start_sec), X(s.end_sec), secTop + SECTIONS / 2, col.ink)
    })
    for (const ch of draft.chords) {
      if (!inView(ch.start_sec, ch.end_sec)) continue
      const edited = ch.source === 'human_edit'
      const mark = marks?.get(ch.chord_id)  // a chord take's report
      ctx.globalAlpha = mark === 'missed' ? 0.3 : edited ? 1 : 0.3 + 0.7 * ch.confidence  // paler: the analysis was less sure
      ctx.fillStyle = col.strong
      round(X(ch.start_sec) + 1, chordTop + 3, X(ch.end_sec) - X(ch.start_sec) - 2, CHORDS - 6)
      if (mark === 'missed') {
        ctx.globalAlpha = 1
        ctx.strokeStyle = col.late; ctx.lineWidth = 1.5; ctx.setLineDash([3, 2])
        ctx.strokeRect(X(ch.start_sec) + 1.5, chordTop + 3.5, X(ch.end_sec) - X(ch.start_sec) - 3, CHORDS - 7); ctx.setLineDash([])
      } else if (mark === 'early' || mark === 'late') {
        ctx.globalAlpha = 1
        ctx.fillStyle = mark === 'early' ? col.early : col.late
        ctx.fillRect(X(ch.start_sec) + 1, chordTop + 3, 3, CHORDS - 6)
      }
      if (edited) { ctx.fillStyle = col.ink; ctx.fillRect(X(ch.start_sec) + 2, chordTop + 3, Math.max(2, X(ch.end_sec) - X(ch.start_sec) - 4), 2) }
      ctx.globalAlpha = 1
      if (sel?.id === ch.chord_id) { ctx.strokeStyle = col.select; ctx.lineWidth = 2; ctx.strokeRect(X(ch.start_sec), chordTop + 2, X(ch.end_sec) - X(ch.start_sec), CHORDS - 4) }
      ctx.font = `bold 12px ${FONT}`
      label(ch.symbol, X(ch.start_sec), X(ch.end_sec), chordTop + CHORDS / 2, col.ink)
      ctx.font = `12px ${FONT}`
    }
    // Ruler: bar numbers.
    ctx.fillStyle = col.head; ctx.fillRect(HEAD, 0, w - HEAD, RULER)
    ctx.fillStyle = col.muted
    const tick = (t: number, text: string, big: boolean) => {
      const x = Math.round(X(t))
      if (x < HEAD - 40 || x > w) return
      ctx.fillRect(x, big ? 10 : 18, 1, big ? RULER - 10 : RULER - 18)
      if (text) ctx.fillText(text, x + 4, 11)
    }
    if (beats.length) {
      let bar = 0
      const every = pps < 30 ? 4 : pps < 60 ? 2 : 1
      for (const b of beats) { if (b.is_downbeat) bar++; if (b.time_sec >= t0 - 2 && b.time_sec <= t1) tick(b.time_sec, b.is_downbeat && (bar - 1) % every === 0 ? String(bar) : '', b.is_downbeat) }
    } else {
      const step = beatLen || 1
      for (let i = Math.max(0, Math.floor(t0 / step)); i * step <= t1; i++)
        tick(i * step, beatLen ? (i % 4 === 0 ? String(i / 4 + 1) : '') : `${i}s`, beatLen ? i % 4 === 0 : true)
    }
    // The loop brace, across every lane.
    if (loop.from > 0 || loop.to > 0) {
      const a = X(loop.from), b = loop.to > 0 ? X(loop.to) : null
      ctx.save(); ctx.beginPath(); ctx.rect(HEAD, 0, w - HEAD, h); ctx.clip()
      if (b !== null) {
        ctx.fillStyle = col.loop; ctx.fillRect(a, RULER, b - a, h - RULER)
        ctx.fillStyle = col.select
        ctx.globalAlpha = 0.85; ctx.fillRect(a, 2, b - a, 7)
        ctx.globalAlpha = 1; ctx.fillRect(b - 1, 0, 2, h)
      }
      ctx.fillStyle = col.select
      ctx.globalAlpha = 1; ctx.fillRect(a - 1, 0, 2, h)
      ctx.beginPath(); ctx.moveTo(a - 6, 0); ctx.lineTo(a + 6, 0); ctx.lineTo(a, 8); ctx.fill()
      ctx.restore()
    }
    ctx.fillStyle = col.line; ctx.fillRect(HEAD, topH - 1, w - HEAD, 1)

    // Track headers.
    ctx.fillStyle = col.head; ctx.fillRect(0, 0, HEAD, h)
    const header = (y: number, hh: number, name: string, sub = '') => {
      if (y + hh < 0 || y > h) return
      ctx.fillStyle = col.line; ctx.fillRect(0, y + hh - 1, HEAD, 1)
      ctx.fillStyle = col.ink; ctx.font = `bold 12px ${FONT}`; ctx.fillText(name, 10, sub ? y + hh / 2 - 7 : y + hh / 2)
      if (sub) { ctx.fillStyle = col.muted; ctx.font = `11px ${FONT}`; ctx.fillText(sub, 10, y + hh / 2 + 8) }
      ctx.font = `12px ${FONT}`
    }
    header(0, RULER, beats.length || beatLen ? 'Bar' : 'Seconds')
    if (peaks) header(RULER, WAVE, 'Recording', 'the song as heard')
    if (lanes) {
      header(secTop, SECTIONS, 'Sections')
      const found = draft.chords.find((c) => c.source !== 'human_edit')
      header(chordTop, CHORDS, 'Chords', found ? sourceName(found.source) : draft.chords.length ? 'yours' : '')
    }
    // Piano keys beside the roll, one per row.
    ctx.save(); ctx.beginPath(); ctx.rect(0, topH, HEAD, h - topH); ctx.clip()
    for (let p = lo; p <= hi; p++) {
      const y = Y(p), black = BLACK.includes(p % 12)
      ctx.fillStyle = black ? theme['key-black'] : theme['key-white']
      ctx.fillRect(HEAD - KEYS, y, KEYS, ROW - (black ? 0 : 1))
      const name = tab && tabNames ? tabOf(p) : p % 12 === 0 ? noteName(p) : null
      if (name) { ctx.fillStyle = black ? col.ink : col.onNote; ctx.font = `${Math.min(12, ROW - 4)}px ${FONT}`; ctx.fillText(name, HEAD - KEYS + 3, y + ROW / 2); ctx.font = `12px ${FONT}` }
    }
    ctx.fillStyle = col.head; ctx.fillRect(0, topH, HEAD - KEYS, rollH)
    ctx.fillStyle = col.note; ctx.fillRect(0, topH, 4, rollH)  // the part's colour
    ctx.fillStyle = col.ink; ctx.font = `bold 12px ${FONT}`
    ctx.fillText(partLabel.length > 18 ? `${partLabel.slice(0, 17)}…` : partLabel, 10, topH + 14)
    ctx.fillStyle = col.muted; ctx.font = `11px ${FONT}`
    ctx.fillText(readOnly ? 'drill, read only' : part.provenance === 'human_verified' ? 'checked by you' : 'not checked yet', 10, topH + 30)
    if (tab) header(tabTop, tab, instrument.kind === 'harmonica' ? `Harmonica tab` : 'Guitar tab', instrument.kind === 'harmonica' ? `${instrument.key} ${instrument.layout === 'chromatic' ? 'chromatic' : 'harp'}` : 'standard tuning')
    ctx.restore()
    ctx.fillStyle = col.line; ctx.fillRect(HEAD - 1, 0, 1, h)
  })

  // --- what is being played: drawn every frame over the roll, outside React --------------------
  // The notes heard now are named beside their row and lit on the keys, also while nothing plays.
  // During a jam they leave a trail: gold over a note that was right, outlined gold in another
  // octave, pale at the row of any other note.
  const drawLive = useRef(() => {})
  drawLive.current = () => {
    const c = liveCanvas.current
    if (!c) return
    const { w, h } = view, dpr = window.devicePixelRatio || 1
    if (c.width !== Math.round(w * dpr) || c.height !== Math.round(h * dpr)) {
      c.width = Math.round(w * dpr); c.height = Math.round(h * dpr); c.style.width = `${w}px`; c.style.height = `${h}px`
    }
    const ctx = c.getContext('2d')!
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0)
    ctx.clearRect(0, 0, w, h)
    ctx.textBaseline = 'middle'
    const t = latest.current, gold = theme['take-on'], pale = theme['text-primary'], dark = theme['surface-app']
    const j = t?.jam?.tag?.kind === playheadKind ? t.jam : null
    const at = j && j.elapsed_sec >= 0 ? jamSongTime(j) : null
    const right = j ? X(jamSongTime(j)) : 0  // where the playhead is
    const pill = (text: string, y: number, good: boolean) => {
      ctx.font = `bold 18px ${FONT}`
      const ww = ctx.measureText(text).width + 16
      const x = !j || right < HEAD ? HEAD + 8 : Math.min(right - ww - 8 >= HEAD ? right - ww - 8 : right + 8, w - ww - 4)
      ctx.fillStyle = good ? gold : dark; ctx.strokeStyle = good ? dark : pale; ctx.lineWidth = 2
      ctx.beginPath(); ctx.roundRect(x, y - 14, ww, 28, 5); ctx.fill(); ctx.stroke()
      ctx.fillStyle = good ? theme['key-label'] : pale
      ctx.fillText(text, x + 8, y + 1)
    }

    if (instrument.kind === 'chords') {
      const ch = t?.chord
      if (!ch || !lanes) return
      const due = at === null ? undefined : draft.chords.find((x) => x.start_sec <= at && at < x.end_sec)
      const good = !!due && String(chordTones(due)) === String(chordTones(ch))
      return pill(`${prettyChord(ch.symbol)}${good ? ' ✓' : due ? `, not ${prettyChord(due.symbol)}` : ''}`, chordTop + CHORDS / 2, good)
    }

    const input = profile(instrument.kind).input
    const heard = heardNow(t, input)
    // The mic hears what was played a round trip ago, and the engine says when that was.
    const when = at === null ? null : input === 'midi' ? at : t!.audio_input?.aligned_song_time_sec ?? null
    if (when !== null) extend(trail.current, heard, when, sure)
    if (heard.length || performance.now() - lastHeard.current.at > 150) lastHeard.current = { notes: heard, at: performance.now() }  // through short gaps

    const bottom = Math.min(h, tabTop)  // the tablature is below
    ctx.save()
    ctx.beginPath(); ctx.rect(0, topH, w, bottom - topH); ctx.clip()
    const now = [...new Set(lastHeard.current.notes.map(Math.round))].sort((a, b) => b - a)
    for (const p of now) {
      ctx.fillStyle = gold
      ctx.globalAlpha = 0.18; ctx.fillRect(HEAD, Y(p), w - HEAD, ROW)
      ctx.globalAlpha = 1; if (p >= lo && p <= hi) ctx.fillRect(HEAD - KEYS, Y(p), KEYS, ROW - 1)
    }
    ctx.beginPath(); ctx.rect(HEAD, topH, w - HEAD, bottom - topH); ctx.clip()
    const bar = (p: number, from: number, to: number, r: Right) => {
      const x = X(from), ww = Math.max(3, (to - from) * pps), y = Y(p)
      if (x > w || x + ww < HEAD) return
      ctx.beginPath(); ctx.roundRect(x, y + 1, ww, ROW - 2, 3)
      if (r === 'yes') { ctx.fillStyle = gold; ctx.fill(); ctx.strokeStyle = pale; ctx.lineWidth = 1.5; ctx.stroke() }
      else if (r === 'octave') { ctx.strokeStyle = gold; ctx.lineWidth = 2; ctx.stroke() }
      else { ctx.fillStyle = pale; ctx.globalAlpha = 0.5; ctx.fill(); ctx.globalAlpha = 1 }
    }
    for (const b of trail.current.bands) {
      bar(b.p, b.from, b.to, b.right)
      if (b.right === 'octave') for (const p of dueAt(sure, b.from)) if ((p - b.p) % 12 === 0) bar(p, b.from, b.to, 'octave')  // and on the note it was meant for
    }
    ctx.strokeStyle = pale; ctx.lineWidth = 1.5; ctx.lineJoin = 'round'
    ctx.beginPath()
    let last = -Infinity
    for (const [s, m] of trail.current.line) {  // how it was sung or bent
      if (X(s) >= HEAD - 20 && X(s) <= w) ctx[s - last < 0.06 ? 'lineTo' : 'moveTo'](X(s), Y(m) + ROW / 2)
      last = s
    }
    ctx.stroke()
    ctx.restore()

    const due = at === null ? [] : dueAt(sure, when ?? at)
    let free = -Infinity  // chords: one name under the other
    for (const p of now) {
      const y = Y(p) + ROW / 2, kept = Math.max(Math.min(Math.max(y, topH + 16), bottom - 16), free)
      free = kept + 30
      const where = y < topH ? ' (above what is shown)' : y > bottom ? ' (below what is shown)' : ''
      pill(advice(p, due, nameOf) + where, kept, judge(p, due) === 'yes')
    }
  }

  // Following, the rows with the notes of the next two seconds stay in view.
  const keepRows = useRef<(t: number) => void>(() => {})
  keepRows.current = (t) => {
    const el = scroller.current
    const ps = sure.filter((n) => n.start_sec < t + 2 && n.start_sec + n.duration_sec > t).map((n) => n.pitch_midi)
    if (!el || !ps.length) return
    const top = (hi - Math.max(...ps)) * ROW, bottom = (hi - Math.min(...ps) + 1) * ROW, room = view.h - topH - tab
    if (top < el.scrollTop || bottom > el.scrollTop + room) el.scrollTop = Math.max(0, (top + bottom - room) / 2)
  }

  useEffect(() => { if (!latest.current?.jam) keepRows.current(view.x / pps) }, [view.h])  // opened, or the lower panel moved

  // --- playhead: moved every frame from telemetry, outside React ----------------------------
  useEffect(() => {
    let raf = 0
    const frame = () => {
      raf = requestAnimationFrame(frame)
      drawLive.current()
      const el = playhead.current, sc = scroller.current
      const j = latest.current?.jam
      if (!el || !sc) return
      if (!j || j.tag?.kind !== playheadKind) { el.style.display = 'none'; return }
      const t = jamSongTime(j)
      const x = HEAD + t * pps - sc.scrollLeft
      if (follow && j.elapsed_sec > 0 && (x > sc.clientWidth * 0.85 || x < HEAD)) {
        sc.scrollLeft = Math.max(0, t * pps - (sc.clientWidth - HEAD) * 0.15)
        autoX.current = sc.scrollLeft
      }
      if (follow) keepRows.current(t)
      el.style.display = x < HEAD || x > sc.clientWidth ? 'none' : 'block'
      el.style.transform = `translateX(${HEAD + t * pps - sc.scrollLeft}px)`
    }
    raf = requestAnimationFrame(frame)
    return () => cancelAnimationFrame(raf)
  }, [pps, follow, playheadKind, latest])

  // --- pointer and keys ------------------------------------------------------------------------
  const where = (e: React.PointerEvent | React.MouseEvent) => {
    const r = canvas.current!.getBoundingClientRect()
    return { px: e.clientX - r.left, py: e.clientY - r.top }
  }
  const noteAt = (px: number, py: number) => tab && py >= tabTop ? undefined : [...draft.notes].reverse().find((n) =>
    px >= X(n.start_sec) && px <= X(n.start_sec + n.duration_sec) + 3 && py >= Y(n.pitch_midi) && py < Y(n.pitch_midi) + ROW)
  const spanAt = <S extends { start_sec: number; end_sec: number }>(list: S[], px: number) =>
    list.find((s) => px >= X(s.start_sec) && px < X(s.end_sec))
  const zoomAt = (factor: number, px = view.w / 2) => {
    const el = scroller.current
    if (!el) return
    const t = T(px)
    const next = Math.min(640, Math.max(8, pps * factor))
    setPps(next)
    requestAnimationFrame(() => { el.scrollLeft = Math.max(0, t * next - (px - HEAD)); autoX.current = el.scrollLeft; measure() })
  }
  const fit = () => {  // the whole song across the view
    const el = scroller.current
    if (!el) return
    setPps(Math.min(640, Math.max(8, (el.clientWidth - HEAD - 8) / end)))
    requestAnimationFrame(() => { el.scrollLeft = 0; autoX.current = 0; measure() })
  }
  const onScroll = () => {
    const el = scroller.current
    measure()
    // Scrolled away by hand while the playhead runs: stop following, and say so.
    if (el && follow && latest.current?.jam && Math.abs(el.scrollLeft - autoX.current) > 2) { setFollow(false); setFollowLost(true) }
  }
  const loopEdge = (px: number) => loop.to > 0 ? (Math.abs(px - X(loop.from)) < 5 ? loop.to : Math.abs(px - X(loop.to)) < 5 ? loop.from : null) : null

  const onPointerDown = (e: React.PointerEvent) => {
    if (e.button) return  // the right button opens a menu
    const { px, py } = where(e)
    if (px < HEAD) return
    if (py < RULER + wave) {  // ruler or waveform: drag a loop (or an edge of it), click a start point
      const edge = loopEdge(px)
      brace.current = edge !== null ? { t: edge, x: -1e6 } : { t: snap(T(px), e.altKey), x: px }
      canvas.current!.setPointerCapture(e.pointerId)
      return
    }
    setGhost(null)
    if (locked) {  // practising: a click on a section loops it
      const s = py >= secTop && py < chordTop ? spanAt(draft.sections, px) : undefined
      if (s) setLoop({ from: s.start_sec, to: s.end_sec })
      return
    }
    if (tab && py >= tabTop) return choose([])
    if (py >= topH) {
      const n = noteAt(px, py)
      if (!n) {  // empty roll: drag a box around notes (Shift adds to the selection)
        marquee.current = { x: px, y: py, base: e.shiftKey ? picked : [] }
        canvas.current!.setPointerCapture(e.pointerId)
        return
      }
      if (e.shiftKey) {  // add or take away one note
        const has = picked.includes(n.note_id)
        const ids = has ? picked.filter((x) => x !== n.note_id) : [...picked, n.note_id]
        return choose(ids, has ? ids[ids.length - 1] : n.note_id)
      }
      const group = picked.includes(n.note_id) ? picked : [n.note_id]
      choose(group, n.note_id)
      const resize = px > X(n.start_sec + n.duration_sec) - 6
      let origs = draft.notes.filter((m) => group.includes(m.note_id))
      let what = group.length > 1 ? `Move ${group.length} notes` : 'Move note'
      let id = n.note_id
      if (e.altKey && !resize) {  // Alt-drag: move copies, leave the notes
        origs = origs.map((m) => ({ ...m, ...EDITED, note_id: newId('n') }))
        id = origs[draft.notes.filter((m) => group.includes(m.note_id)).findIndex((m) => m.note_id === n.note_id)].note_id  // same order
        setDraft({ ...draft, notes: [...draft.notes, ...origs] })
        choose(origs.map((m) => m.note_id), id)
        what = origs.length > 1 ? `Copy ${origs.length} notes` : 'Copy note'
      }
      drag.current = { id, mode: resize ? 'resize' : 'move', x: px, y: py, origs: resize ? origs.filter((m) => m.note_id === id) : origs,
                       before: draft, what: resize ? 'Change length' : what, from: group, clicked: n.note_id }
      canvas.current!.setPointerCapture(e.pointerId)
    } else if (py >= chordTop) {
      const c = spanAt(draft.chords, px)
      setPicked([]); setSel(c ? { kind: 'chord', id: c.chord_id } : null)
    } else {
      const s = spanAt(draft.sections, px)
      setPicked([]); setSel(s ? { kind: 'section', id: s.section_id } : null)
    }
  }
  const onPointerMove = (e: React.PointerEvent) => {
    const { px, py } = where(e)
    const b = brace.current
    if (b) {
      if (Math.abs(px - b.x) < 4) return
      const t = snap(T(px), e.altKey)
      setLoop({ from: Math.min(b.t, t), to: Math.max(b.t, t) })
      return
    }
    const m = marquee.current
    if (m) {
      const bx = { x0: m.x, y0: m.y, x1: px, y1: py }
      setBox(bx)
      const [a0, a1] = [Math.min(bx.x0, bx.x1), Math.max(bx.x0, bx.x1)], [b0, b1] = [Math.min(bx.y0, bx.y1), Math.max(bx.y0, bx.y1)]
      const inside = draft.notes.filter((n) => X(n.start_sec + n.duration_sec) >= a0 && X(n.start_sec) <= a1 && Y(n.pitch_midi) + ROW >= b0 && Y(n.pitch_midi) <= b1)
      choose([...new Set([...m.base, ...inside.map((n) => n.note_id)])])
      return
    }
    const d = drag.current
    const hover = !d && py >= topH && px > HEAD ? noteAt(px, py) : undefined
    if (canvas.current) canvas.current.style.cursor = d ? 'grabbing' : py < RULER + wave && px > HEAD ? (loopEdge(px) !== null ? 'ew-resize' : 'text')
      : locked ? (lanes && px > HEAD && py >= secTop && py < chordTop && spanAt(draft.sections, px) ? 'pointer' : 'default')
      : hover ? (px > X(hover.start_sec + hover.duration_sec) - 6 ? 'ew-resize' : e.altKey ? 'copy' : 'grab') : 'default'
    if (!d) {
      const g = !locked && py >= topH && px > HEAD && !hover && !(tab && py >= tabTop) ? { t: snap(T(px), e.altKey), p: hi - Math.floor((py - topH + view.y) / ROW) } : null
      if (g?.t !== ghost?.t || g?.p !== ghost?.p) setGhost(g && g.p >= lo && g.p <= hi ? g : null)
      return
    }
    const dt = (px - d.x) / pps
    const lead = d.origs.find((o) => o.note_id === d.id) ?? d.origs[0]
    let moved: Map<string, Note>
    if (d.mode === 'move') {
      const shift = snap(lead.start_sec + dt, e.altKey && d.what.startsWith('Move')) - lead.start_sec
      const dp = -Math.round((py - d.y) / ROW)
      moved = new Map(d.origs.map((o) => [o.note_id, editNote(o, { start_sec: Math.max(0, o.start_sec + shift),
                                                                       pitch_midi: Math.max(0, Math.min(127, o.pitch_midi + dp)) })]))
    } else {
      moved = new Map([[lead.note_id, editNote(lead, { duration_sec: Math.max(gridStep(), snap(lead.start_sec + lead.duration_sec + dt, e.altKey) - lead.start_sec) })]])
    }
    setDraft((cur) => ({ ...cur, notes: cur.notes.map((n) => moved.get(n.note_id) ?? n) }))
  }
  const onPointerUp = (e: React.PointerEvent) => {
    const b = brace.current
    brace.current = null
    if (b) {
      if (Math.abs(where(e).px - b.x) < 4) setLoop({ from: b.t, to: 0 })  // a click: play from here
      return
    }
    if (marquee.current) {
      if (!box) choose(marquee.current.base)  // a click on nothing
      marquee.current = null
      setBox(null)
      return
    }
    const d = drag.current
    drag.current = null
    if (!d) return
    const lead = d.origs.find((o) => o.note_id === d.id)!
    const now = draft.notes.find((n) => n.note_id === d.id)
    const moved = now && (now.start_sec !== lead.start_sec || now.pitch_midi !== lead.pitch_midi || now.duration_sec !== lead.duration_sec)
    if (moved) { setUndo((u) => [...u.slice(-99), { d: d.before, what: d.what }]); setRedo([]); setStatus('') }
    else {  // a plain click: leave the notes as they were, source and all, drop unmoved copies; one note selected
      setDraft(d.before)
      choose([d.clicked])
    }
  }

  const onDoubleClick = (e: React.MouseEvent) => {
    if (locked) return
    const { px, py } = where(e)
    if (px < HEAD || py < RULER + wave || (tab && py >= tabTop)) return
    const t = snap(T(px), e.altKey)
    if (py >= topH) {
      if (noteAt(px, py)) return
      const p = hi - Math.floor((py - topH + view.y) / ROW)
      if (p < lo || p > hi) return
      const n: Note = { note_id: newId('n'), pitch_midi: p, start_sec: t, duration_sec: beatLen || 0.5, cents_offset: 0,
                        velocity: 90, pitch_contour: null, instrument_meta: null, ...EDITED }
      change({ ...draft, notes: [...draft.notes, n].sort((a, b) => a.start_sec - b.start_sec) }, 'Add note')
      choose([n.note_id])
    } else if (py >= chordTop) {
      if (spanAt(draft.chords, px)) return
      const prev = [...draft.chords].reverse().find((x) => x.start_sec < t)
      const next = draft.chords.find((x) => x.start_sec > t)
      const symbol = prev?.symbol ?? 'C'
      const parsed = parseChord(symbol) ?? { root: 'C', quality: 'maj', bass: null }
      const ch: Chord = { chord_id: newId('ch'), symbol, ...parsed, start_sec: t, end_sec: Math.min(next?.start_sec ?? end, t + (beatLen ? 4 * beatLen : 2)),
                          alternatives: [], ...EDITED }
      change({ ...draft, chords: [...draft.chords, ch].sort((a, b) => a.start_sec - b.start_sec) }, 'Add chord')
      setSel({ kind: 'chord', id: ch.chord_id })
    } else {
      if (spanAt(draft.sections, px)) return
      const next = draft.sections.find((x) => x.start_sec > t)
      const sec: Section = { section_id: newId('s'), label: 'New section', start_sec: t, end_sec: next?.start_sec ?? end, ...EDITED }
      change({ ...draft, sections: [...draft.sections, sec].sort((a, b) => a.start_sec - b.start_sec) }, 'Add section')
      setSel({ kind: 'section', id: sec.section_id })
    }
  }

  const onContextMenu = (e: React.MouseEvent) => {
    const { px, py } = where(e)
    const t = px < HEAD ? loop.from : Math.max(0, snap(T(px), e.altKey))
    const n = px >= HEAD && py >= topH ? noteAt(px, py) : undefined
    const s = px >= HEAD && py >= secTop && py < chordTop ? spanAt(draft.sections, px) : undefined
    const ids = n ? (picked.includes(n.note_id) ? picked : [n.note_id]) : []
    const its = new Set(ids), these = ids.length > 1 ? `${ids.length} notes` : 'note'
    if (n && !locked) choose(ids, n.note_id)
    const edit = (what: string, how: (n: Note) => Partial<Note>) => () =>
      change({ ...draft, notes: draft.notes.map((m) => its.has(m.note_id) ? editNote(m, how(m)) : m) }, what)
    const double = () => {  // right behind themselves, on the grid
      const all = draft.notes.filter((m) => its.has(m.note_id))
      const from = Math.min(...all.map((m) => m.start_sec)), by = Math.max(gridStep(), snap(Math.max(...all.map((m) => m.start_sec + m.duration_sec))) - from)
      const more = all.map((m) => ({ ...m, ...EDITED, note_id: newId('n'), start_sec: m.start_sec + by }))
      change({ ...draft, notes: [...draft.notes, ...more].sort((a, b) => a.start_sec - b.start_sec) }, `Duplicate ${these}`)
      choose(more.map((m) => m.note_id))
    }
    openMenu(e, [
      ...(n && !readOnly ? locked
        ? [{ label: 'Correct this note', off: playing, run: () => { setEditing(true); choose([n.note_id]) } }, null]
        : [{ label: `Duplicate ${these}`, run: double },
           { label: 'An octave higher', keys: 'Shift+↑', run: edit('Octave up', (m) => ({ pitch_midi: Math.min(127, m.pitch_midi + 12) })) },
           { label: 'An octave lower', keys: 'Shift+↓', run: edit('Octave down', (m) => ({ pitch_midi: Math.max(0, m.pitch_midi - 12) })) },
           { label: 'Start on the grid', run: edit(`Quantize ${these}`, (m) => ({ start_sec: snap(m.start_sec) })) },
           { label: `Remove ${these}`, keys: 'Del', run: () => remove([...its]) }, null] : []),
      ...(readOnly ? [] : [
        { label: 'Play from here', off: playing, run: () => playFrom(n ? n.start_sec : t) },
        ...(s ? [{ label: `Loop “${s.label}”`, off: playing, run: () => setLoop({ from: s.start_sec, to: s.end_sec }) }] : []),
        ...(loop.to ? [{ label: 'Clear the loop', off: playing, run: () => setLoop({ from: 0, to: 0 }) }] : []),
        null,
        ...(s ? [{ label: `Export “${s.label}” as MIDI`, off: !!undo.length, run: () => exportMidi(s.start_sec, s.end_sec) }] : []),
        { label: loop.to ? `Export the loop as MIDI${undo.length ? ' (save first)' : ''}` : 'Export as MIDI: drag on the ruler first', off: !loop.to || !!undo.length, run: () => exportMidi(loop.from, loop.to) },
        null]),
      { label: 'Fit the whole song', keys: 'Z', run: fit },
      ...(readOnly ? [] : [{ label: locked ? 'Edit this part' : 'Back to practising', keys: 'E', off: playing, run: () => setEditing(locked) }]),
    ])
  }

  const remove = (ids?: string[]) => {
    if (ids) {
      const gone = new Set(ids)
      change({ ...draft, notes: draft.notes.filter((n) => !gone.has(n.note_id)) }, ids.length > 1 ? `Remove ${ids.length} notes` : 'Remove note')
      return choose([])
    }
    if (!sel || locked) return
    const gone = new Set([sel.id, ...picked])
    const what = sel.kind === 'note' ? (gone.size > 1 ? `Remove ${gone.size} notes` : 'Remove note') : `Remove ${sel.kind}`
    change({ notes: draft.notes.filter((n) => !gone.has(n.note_id)), chords: draft.chords.filter((c) => c.chord_id !== sel.id),
             sections: draft.sections.filter((s) => s.section_id !== sel.id) }, what)
    choose([])
  }
  const onKeyDown = (e: React.KeyboardEvent) => {
    const mod = e.ctrlKey || e.metaKey
    if (mod && locked) return
    if (mod && e.key.toLowerCase() === 'z') { e.preventDefault(); if (e.shiftKey) fwd(); else back(); return }
    if (mod && e.key.toLowerCase() === 'y') { e.preventDefault(); fwd(); return }
    if (e.key === '+' || e.key === '=') { zoomAt(1.5); return }
    if (e.key === '-') { zoomAt(1 / 1.5); return }
    if (e.key.toLowerCase() === 'z' && !mod) { fit(); return }
    if (e.key === 'Escape') { choose([]); return }
    if (!sel || locked) return
    if (e.key === 'Delete' || e.key === 'Backspace') { e.preventDefault(); remove(); return }
    const ids = sel.kind === 'note' ? new Set([sel.id, ...picked]) : new Set<string>()
    if (!ids.size) return
    const step = e.shiftKey ? 12 : 1
    const moves: Record<string, (n: Note) => Partial<Note>> = {
      ArrowUp: (n) => ({ pitch_midi: Math.min(127, n.pitch_midi + step) }), ArrowDown: (n) => ({ pitch_midi: Math.max(0, n.pitch_midi - step) }),
      ArrowLeft: (n) => ({ start_sec: snap(n.start_sec - gridStep()) }), ArrowRight: (n) => ({ start_sec: snap(n.start_sec + gridStep()) }),
    }
    const mv = moves[e.key]
    if (!mv) return
    e.preventDefault()
    const first = mv(draft.notes.find((n) => ids.has(n.note_id))!)
    change({ ...draft, notes: draft.notes.map((n) => (ids.has(n.note_id) ? editNote(n, mv(n)) : n)) }, noteWhat(first, ids.size))
  }
  const onWheel = (e: React.WheelEvent) => {
    if (!e.ctrlKey && !e.metaKey) return
    e.preventDefault()
    zoomAt(e.deltaY < 0 ? 1.25 : 0.8, where(e).px)
  }
  // React's wheel listener is passive: Ctrl+wheel would zoom the page as well.
  useEffect(() => {
    const el = scroller.current
    if (!el) return
    const stop = (e: WheelEvent) => {
      if (e.ctrlKey || e.metaKey) e.preventDefault()
      else if (e.shiftKey && !e.deltaX) {  // Shift+wheel scrolls along the song
        e.preventDefault()
        el.scrollLeft += e.deltaY * (e.deltaMode === 1 ? 16 : 1)
      }
    }
    el.addEventListener('wheel', stop, { passive: false })
    return () => el.removeEventListener('wheel', stop)
  }, [])

  const save = async () => {
    setStatus('Saving…')
    try {
      await api(`/songs/${songId}/tracks/${part.track_id}`, { method: 'PATCH', json: draft })
      setUndo([]); setRedo([])
      setStatus('Saved. This part is now marked as checked by you.')
      onSaved()
    } catch (e) {
      setStatus(`Not saved: ${(e as Error).message}`)
    }
  }

  const edits = undo.length
  useCommands('arrangement', () => [
    { label: 'Fit the whole song', keys: 'Z', run: fit },
    { label: 'Zoom in', keys: '+', run: () => zoomAt(1.5) },
    { label: 'Zoom out', keys: '−', run: () => zoomAt(1 / 1.5) },
    { label: follow ? 'Stop following the playhead' : 'Follow the playhead', run: () => { setFollow(!follow); setFollowLost(false) } },
    { label: `Undo${undo.length ? `: ${undo[undo.length - 1].what}` : ''}`, keys: 'Ctrl+Z', run: back, off: locked || !undo.length },
    { label: `Redo${redo.length ? `: ${redo[redo.length - 1].what}` : ''}`, keys: 'Ctrl+Shift+Z', run: fwd, off: locked || !redo.length },
    { label: 'Save changes', run: save, off: locked || !undo.length },
    { label: 'Discard changes', run: () => { setDraft(pick(part)); setUndo([]); setRedo([]); choose([]) }, off: locked || !undo.length },
    ...['Auto', 'Beat', '1/8', '1/16', 'Off'].map((k) => ({ label: `Snap: ${k}`, run: () => setSnapName(k), off: locked || snapName === k })),
  ])
  const checked = part.provenance === 'human_verified'
  const selected = sel?.kind === 'note' ? draft.notes.find((n) => n.note_id === sel.id)
    : sel?.kind === 'chord' ? draft.chords.find((c) => c.chord_id === sel.id)
    : sel?.kind === 'section' ? draft.sections.find((s) => s.section_id === sel.id) : undefined

  return (
    <div className="arrangement">
      <div className="toolbar" role="toolbar" aria-label="Arrangement">
        {toolbar}
        {!readOnly && <div className="seg" role="group" aria-label="What you are doing">
          <button className={`tool${editing ? '' : ' on'}`} aria-pressed={!editing} title="Play along: a click changes nothing (E)"
            onClick={() => setEditing(false)}>Practise</button>
          <button className={`tool${editing ? ' on' : ''}`} aria-pressed={editing} title={dirty ? 'There are changes you have not saved (E)' : 'Correct notes, chords and sections (E)'}
            onClick={() => setEditing(true)}>Edit{dirty && !editing ? ' (unsaved)' : ''}</button>
        </div>}
        {canHide && !playing && <label className="inline unsure" title="The notes the analysis was least sure of go first. They are not shown, played or scored, but nothing is deleted.">
          Hide unsure notes<input type="range" min={0} max={Math.max(...found)} step={0.01} value={hide} onChange={(e) => setHide(+e.target.value)}
            aria-valuetext={`${sure.length} of ${draft.notes.length} notes shown`} />
          <output>{sure.length} of {draft.notes.length}</output></label>}
        {locked && (playing || !canHide) && <Legend marks={marks} playing={playing} sections={lanes > 0 && draft.sections.length > 0} loop={loop.to > 0} drill={readOnly} />}
        <span className="spacer" />
        {!locked && <label className="inline" title="Where notes and the loop land. Hold Alt to place freely.">Snap<select value={snapName} onChange={(e) => setSnapName(e.target.value)}>
          {Object.keys(SNAPS).map((k) => <option key={k} value={k}>{k === 'Auto' ? `Auto (${['', 'beat', '1/8', '', '1/16'][div]})` : k}</option>)}
        </select></label>}
        <div className="seg" role="group" aria-label="Zoom">
          <button className="tool" onClick={() => zoomAt(1 / 1.5)} aria-label="Zoom out" title="Zoom out (−)">−</button>
          <button className="tool" onClick={() => zoomAt(1.5)} aria-label="Zoom in" title="Zoom in (+, or Ctrl+wheel)">+</button>
          <button className="tool" onClick={fit} title="Fit the whole song (Z)">Fit</button>
        </div>
        <button className={`tool${follow ? ' on' : ''}`} aria-pressed={follow} onClick={() => { setFollow(!follow); setFollowLost(false) }}
          title="Keep the playhead in view">Follow</button>
        {tab > 0 && <button className={`tool${tabNames ? ' on' : ''}`} aria-pressed={tabNames} onClick={() => { setTabNames(!tabNames); localStorage.setItem('f0craft.tabNames', tabNames ? '0' : '1') }}
          title={instrument.kind === 'harmonica' ? 'Holes on the notes instead of their names: − is draw, each \' a half-step bend' : 'String:fret on the notes instead of their names'}>Tab on notes</button>}
        {!locked && <>
          <div className="seg" role="group" aria-label="History">
            <button className="tool" disabled={!edits} onClick={back} title="Undo (Ctrl+Z)">Undo</button>
            <button className="tool" disabled={!redo.length} onClick={fwd} title="Redo (Ctrl+Shift+Z)">Redo</button>
          </div>
          <button className="primary small" onClick={save} disabled={!edits && checked}
            title={edits ? 'Not saved yet, but kept in this browser' : checked ? 'You have checked or corrected this part' : 'Say that the notes are right as they are'}>
            {edits ? 'Save changes' : checked ? 'Checked' : 'Mark as checked'}</button>
        </>}
      </div>
      <div className={`arr-body${locked ? ' practising' : ''}`}>
        <div className="arr-stage">
          <div ref={scroller} className="arr-scroll" tabIndex={0} onKeyDown={onKeyDown} onScroll={onScroll} onWheel={onWheel}
               aria-label={`Arrangement timeline. Drag on the ruler to set a loop, click it to play from there. ${locked ? '' : 'Double-click a lane to add a note, chord or section; drag notes to move them, their right edge to resize. Shift-click or drag a box to select several notes, Alt-drag to copy them. Arrow keys nudge, Delete removes, Ctrl+Z undoes. '}Plus and minus zoom, Z fits the song.`}>
            <div style={{ width: contentW, height: contentH }}>
              <canvas ref={canvas} onPointerDown={onPointerDown} onPointerMove={onPointerMove} onPointerUp={onPointerUp}
                      onDoubleClick={onDoubleClick} onContextMenu={onContextMenu} onPointerLeave={() => setGhost(null)} />
            </div>
          </div>
          <canvas ref={liveCanvas} className="live-notes" aria-hidden="true" />
          <div ref={playhead} className="playhead" aria-hidden="true" />
          {followLost && !follow && <button className="tool follow-back" onClick={() => { setFollow(true); setFollowLost(false) }}>
            Follow is off: back to the playhead</button>}
        </div>
        {!locked && <Inspector sel={sel} picked={picked.length} item={selected} part={part} draft={draft} marks={marks} status={status}
          undo={undo} redo={redo} backN={backN} fwdN={fwdN}
          setNote={setNote} setChord={setChord} setSection={setSection} remove={() => remove()}
          hidden={draft.notes.length - sure.length} removeHidden={() => change({ ...draft, notes: sure }, `Remove ${draft.notes.length - sure.length} unsure notes`)}
          loopTo={(a, b) => setLoop({ from: a, to: b })} />}
      </div>
    </div>
  )
}

// Beside the part while practising: how to choose what to play, what the colours of your playing
// mean while it runs, and what the marks of the chosen take mean afterwards.
function Legend({ marks, playing, sections, loop, drill }: { marks: Map<string, Mark> | null; playing: boolean; sections: boolean; loop: boolean; drill: boolean }) {
  if (playing) return <p className="legend">Your playing: <i><span className="hit" /> right</i> <i><span className="octave" /> another octave</i> <i><span className="other" /> another note</i></p>
  if (marks) return <p className="legend">Your take: <i><span className="hit" /> on time</i> <i><span className="early" /> early</i> <i><span className="late" /> late</i> <i><span className="missed" /> missed</i></p>
  return drill || loop ? null : <p className="legend">Drag along the bar numbers{sections ? ', or click a section,' : ''} to loop it</p>
}

// The selected note, chord or section, with every field the analysis gave it; else the part.
function Inspector({ sel, picked, item, part, draft, marks, status, undo, redo, backN, fwdN, setNote, setChord, setSection, remove, hidden, removeHidden, loopTo }: {
  sel: Sel; picked: number; item: Note | Chord | Section | undefined; part: PartTrack; draft: Draft; marks: Map<string, Mark> | null
  undo: Step[]; redo: Step[]; backN: (k: number) => void; fwdN: (k: number) => void
  status: string; setNote: (id: string, p: Partial<Note>) => void; setChord: (id: string, p: Partial<Chord>) => void
  setSection: (id: string, p: Partial<Section>) => void; remove: () => void; hidden: number; removeHidden: () => void; loopTo: (a: number, b: number) => void
}) {
  const [symbol, setSymbol] = useState('')
  const [err, setErr] = useState('')
  useEffect(() => { setSymbol(sel?.kind === 'chord' ? (item as Chord).symbol : ''); setErr('') }, [sel?.id, item])
  const sure = (c: number, source: string) => source === 'human_edit' ? 'set by you'
    : <><Meter v={c} /> {Math.round(100 * c)}% sure, from {sourceName(source)}</>

  let body: ReactNode
  if (picked > 1) {
    body = <>
      <h3>{picked} notes</h3>
      <p className="muted">Drag one to move them all, Alt-drag to copy them. Arrow keys nudge them, Shift by an octave.</p>
    </>
  } else if (sel?.kind === 'note' && item) {
    const n = item as Note
    const m = marks?.get(n.note_id)
    body = <>
      <h3>Note {noteName(n.pitch_midi)}</h3>
      <p className="muted">{sure(n.confidence, n.source)}</p>
      {m && <p className={`mark ${m}`}>In the selected take: {m === 'hit' ? 'played on time' : m === 'missed' ? 'missed' : `played ${m}`}</p>}
      <div className="fields">
        <label>Pitch<span className="stepper">
          <button className="tool" onClick={() => setNote(n.note_id, { pitch_midi: n.pitch_midi - 1 })} aria-label="Down a semitone">−</button>
          <output>{noteName(n.pitch_midi)}</output>
          <button className="tool" onClick={() => setNote(n.note_id, { pitch_midi: n.pitch_midi + 1 })} aria-label="Up a semitone">+</button>
        </span></label>
        <NumField label="Start (s)" value={n.start_sec} onSet={(v) => setNote(n.note_id, { start_sec: Math.max(0, v) })} />
        <NumField label="Length (s)" value={n.duration_sec} onSet={(v) => setNote(n.note_id, { duration_sec: Math.max(0.01, v) })} />
        {n.velocity != null && <NumField label="Velocity" value={n.velocity} step={1}
          onSet={(v) => setNote(n.note_id, { velocity: Math.round(Math.min(127, Math.max(1, v))) })} />}
      </div>
      {n.cents_offset ? <p className="muted">Sung or played {Math.abs(n.cents_offset).toFixed(0)} cents {n.cents_offset > 0 ? 'sharp' : 'flat'} of {noteName(n.pitch_midi)}.</p> : null}
    </>
  } else if (sel?.kind === 'chord' && item) {
    const c = item as Chord
    const apply = (s: string) => {
      const parsed = parseChord(s)
      if (!parsed) return setErr(`"${s}" isn't a chord symbol this editor reads. Try G, Am7 or D/F#.`)
      setErr('')
      setChord(c.chord_id, { symbol: s.trim(), ...parsed, alternatives: [] })
    }
    body = <>
      <h3>Chord {c.symbol}</h3>
      <p className="muted">{sure(c.confidence, c.source)}</p>
      <form className="fields" onSubmit={(e) => { e.preventDefault(); apply(symbol) }}>
        <label>Symbol<input value={symbol} onChange={(e) => setSymbol(e.target.value)} placeholder="G, Am7, D/F#" /></label>
        <button className="tool" disabled={symbol.trim() === c.symbol}>Set</button>
      </form>
      {err && <p className="error">{err}</p>}
      {!!c.alternatives?.length && <div className="alts">
        <p className="muted">The analysis also considered</p>
        {c.alternatives.map((a) => (
          <button key={a.symbol} className="tool alt" onClick={() => apply(a.symbol)}>
            <b>{a.symbol}</b> <Meter v={a.confidence} /> {Math.round(100 * a.confidence)}%</button>))}
      </div>}
      <p className="muted">{clock(c.start_sec)} to {clock(c.end_sec)}</p>
    </>
  } else if (sel?.kind === 'section' && item) {
    const s = item as Section
    body = <>
      <h3>Section</h3>
      <p className="muted">{sure(s.confidence, s.source)}</p>
      <div className="fields">
        <label>Name<input defaultValue={s.label} key={s.section_id + s.label}
          onBlur={(e) => e.target.value !== s.label && setSection(s.section_id, { label: e.target.value })}
          onKeyDown={(e) => e.key === 'Enter' && (e.target as HTMLInputElement).blur()} /></label>
      </div>
      <p className="muted">{clock(s.start_sec)} to {clock(s.end_sec)}</p>
      <button className="tool" onClick={() => loopTo(s.start_sec, s.end_sec)}>Loop this section</button>
    </>
  } else {
    const conf = draft.notes.length ? draft.notes.reduce((a, n) => a + n.confidence, 0) / draft.notes.length : 0
    const weak = draft.chords.filter((c) => c.source !== 'human_edit' && c.confidence < 0.4).length
    body = <>
      <h3>This part</h3>
      <p className="muted">{part.provenance === 'human_verified' ? 'Checked by you.' : `Found by ${part.algorithm ?? 'analysis'}, not checked yet.`}</p>
      <dl className="facts">
        <div><dt>Notes</dt><dd>{draft.notes.length}</dd></div>
        <div><dt>Average note confidence</dt><dd>{Math.round(100 * conf)}%</dd></div>
        <div><dt>Chords</dt><dd>{draft.chords.length}{weak ? <span className="muted">, {weak} uncertain</span> : null}</dd></div>
        <div><dt>Sections</dt><dd>{draft.sections.length}</dd></div>
      </dl>
      {hidden > 0 && <button className="tool" onClick={removeHidden}>Remove the {hidden} hidden {hidden === 1 ? 'note' : 'notes'}</button>}
      {marks && <p className="legend"><i><span className="hit" /> on time</i> <i><span className="early" /> early</i> <i><span className="late" /> late</i> <i><span className="missed" /> missed</i></p>}
      <ul className="keys">
        <li><kbd>Space</kbd> play or stop</li>
        <li>Drag the ruler to loop a stretch</li>
        <li>Double-click a lane to add</li>
        <li><kbd>←</kbd><kbd>→</kbd><kbd>↑</kbd><kbd>↓</kbd> nudge, <kbd>Shift</kbd> for an octave</li>
        <li><kbd>Del</kbd> remove, <kbd>Ctrl</kbd>+<kbd>Z</kbd> undo</li>
        <li><kbd>Shift</kbd>-click or drag a box to select, <kbd>Alt</kbd>-drag to copy</li>
        <li><kbd>Z</kbd> fit the song, <kbd>Ctrl</kbd>+wheel zoom</li>
      </ul>
      {(undo.length > 0 || redo.length > 0) && <div className="history">
        <h3>History</h3>
        <ol>
          <li><button className={`tool${undo.length ? '' : ' on'}`} onClick={() => backN(undo.length)}>As saved</button></li>
          {undo.map((e, i) => <li key={`u${i}`}><button className={`tool${i === undo.length - 1 ? ' on' : ''}`}
            onClick={() => backN(undo.length - 1 - i)}>{e.what}</button></li>)}
          {[...redo].reverse().map((e, i) => <li key={`r${i}`} className="undone"><button className="tool" onClick={() => fwdN(i + 1)}>{e.what}</button></li>)}
        </ol>
      </div>}
    </>
  }
  return (
    <aside className={`inspector${sel || status.startsWith('Not saved') ? '' : ' unused'}`} aria-label="Inspector">
      {body}
      {sel && <button className="tool danger" onClick={remove}>Remove</button>}
      {status && <p className={status.startsWith('Not saved') ? 'error' : 'muted'} role="status">{status}</p>}
    </aside>
  )
}

const Meter = ({ v }: { v: number }) => <span className="meter" aria-hidden="true"><span style={{ width: `${Math.round(100 * v)}%` }} /></span>

function NumField({ label, value, onSet, step = 0.01 }: { label: string; value: number; onSet: (v: number) => void; step?: number }) {
  return (
    <label>{label}<input type="number" step={step} defaultValue={+value.toFixed(3)} key={value}
      onBlur={(e) => { const v = +e.target.value; if (Number.isFinite(v) && v !== +value.toFixed(3)) onSet(v) }}
      onKeyDown={(e) => e.key === 'Enter' && (e.target as HTMLInputElement).blur()} /></label>
  )
}
