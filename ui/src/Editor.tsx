// Song study and arrangement editor (spec §6.1.2): one part on a timeline of the recording's
// waveform, sections, chords, a piano roll and, for harmonica and guitar, its tablature. Fixes are saved through PATCH,
// which marks the part human_verified. Notes and chords nobody touched keep their confidence
// and source; anything edited becomes source "human_edit" at confidence 1.
import { useEffect, useRef, useState } from 'react'
import { api } from './api'
import type { Instrument } from './App'
import { guitarSpot, harpTabFor, noteName, parseChord } from './instrument'

type Note = { note_id: string; pitch_midi: number; start_sec: number; duration_sec: number; cents_offset: number;
              confidence: number; source: string; velocity?: number | null; pitch_contour?: unknown[] | null;
              instrument_meta?: unknown | null }
type Chord = { chord_id: string; symbol: string; root: string; quality: string; bass?: string | null; start_sec: number;
               end_sec: number; confidence: number; source: string; alternatives?: unknown[] }
export type Beat = { time_sec: number; beat_number: number; is_downbeat: boolean }
type Section = { section_id: string; label: string; start_sec: number; end_sec: number; confidence: number; source: string }
export type PartTrack = { track_id: string; role: string; instrument: string; provenance: string; algorithm?: string | null;
                          notes: Note[]; chords: Chord[]; sections: Section[] }
type Draft = Pick<PartTrack, 'notes' | 'chords' | 'sections'>
type Sel = { kind: 'note' | 'chord' | 'section'; id: string } | null

const RULER = 18, WAVE = 40, SECTIONS = 22, CHORDS = 26, ROW = 12, GUTTER = 0
const EDITED = { source: 'human_edit', confidence: 1 }
const FONT = '"Atkinson Hyperlegible", system-ui, sans-serif'
const css = (name: string) => getComputedStyle(document.documentElement).getPropertyValue(name).trim()
let nextId = 0
const newId = (prefix: string) => `${prefix}_edit_${Date.now().toString(36)}_${nextId++}`

export default function Editor({ songId, part, bpm, duration, instrument, beats, hasAudio, onSaved }: {
  songId: string
  part: PartTrack
  bpm: number | null
  duration: number
  instrument: Instrument
  beats: Beat[]  // the song's detected beats, if any: bars and beats are drawn where they fell
  hasAudio: boolean
  onSaved: () => void
}) {
  const [draft, setDraft] = useState<Draft>(() => pick(part))
  const [undo, setUndo] = useState<Draft[]>([])
  const [sel, setSel] = useState<Sel>(null)
  const [pps, setPps] = useState(80)  // pixels per second
  const [status, setStatus] = useState('')
  const canvas = useRef<HTMLCanvasElement>(null)
  const scroller = useRef<HTMLDivElement>(null)
  const [peaks, setPeaks] = useState<{ per_sec: number; peaks: number[] } | null>(null)
  const [view, setView] = useState(800)  // visible width: only that much is drawn, so any song length fits a canvas
  useEffect(() => {
    setPeaks(null)
    if (hasAudio) api<{ per_sec: number; peaks: number[] }>(`/songs/${songId}/peaks`).then(setPeaks, () => {})
  }, [songId, hasAudio])
  useEffect(() => {
    const el = scroller.current
    if (!el) return
    const ro = new ResizeObserver(() => setView(el.clientWidth))
    ro.observe(el)
    return () => ro.disconnect()
  }, [])
  const drag = useRef<{ id: string; mode: 'move' | 'resize'; x: number; y: number; orig: Note; before: Draft } | null>(null)

  useEffect(() => { setDraft(pick(part)); setUndo([]); setSel(null) }, [part])

  const grid = bpm ? 60 / bpm / 4 : 0.05  // a sixteenth note, or 50 ms without a tempo
  const snap = (t: number) => Math.max(0, Math.round(t / grid) * grid)
  const pitches = draft.notes.map((n) => n.pitch_midi)
  const lo = (pitches.length ? Math.min(...pitches) : 60) - 2, hi = Math.max(lo + 14, (pitches.length ? Math.max(...pitches) : 72) + 2)
  const tab = instrument.kind === 'harmonica' ? 22 : instrument.kind === 'guitar' ? 62 : 0
  const wave = peaks ? WAVE : 0
  const secTop = RULER + wave, chordTop = secTop + SECTIONS
  const rollTop = chordTop + CHORDS
  const height = rollTop + (hi - lo + 1) * ROW + tab
  const end = Math.max(duration, ...draft.notes.map((n) => n.start_sec + n.duration_sec), ...draft.chords.map((c) => c.end_sec)) + 1
  const x = (t: number) => GUTTER + t * pps
  const yOf = (p: number) => rollTop + (hi - p) * ROW

  const change = (next: Draft, before = draft) => {
    setUndo((u) => [...u.slice(-99), before])
    setDraft(next)
    setStatus('')
  }
  const editNote = (n: Note, patch: Partial<Note>): Note => {
    const repitched = patch.pitch_midi !== undefined && patch.pitch_midi !== n.pitch_midi
    // A new pitch makes the measured cents, contour and harp/guitar position wrong: drop them.
    return { ...n, ...patch, ...EDITED, ...(repitched ? { cents_offset: 0, pitch_contour: null, instrument_meta: null } : {}) }
  }

  // --- drawing ---------------------------------------------------------------------------------
  useEffect(() => {
    const c = canvas.current
    if (!c) return
    const left = scroller.current?.scrollLeft ?? 0
    const w = Math.min(view, Math.ceil(x(end)))
    const dpr = window.devicePixelRatio || 1
    c.width = w * dpr
    c.height = height * dpr
    c.style.width = `${w}px`
    c.style.height = `${height}px`
    const ctx = c.getContext('2d')!
    ctx.setTransform(dpr, 0, 0, dpr, -left * dpr, 0)  // draw in timeline coordinates; the canvas shows [left, left + w)
    ctx.clearRect(left, 0, w, height)
    const t0 = left / pps, t1 = (left + w) / pps  // the seconds in view
    const inView = (a: number, b: number) => b >= t0 && a <= t1
    ctx.font = `12px ${FONT}`
    ctx.textBaseline = 'middle'
    const lane = css('--lane'), faint = css('--lane-faint'), ink = css('--ink'), muted = css('--muted')
    const found = css('--stable'), edited = css('--vibrato'), picked = ink

    // Ruler and grid: the detected bars and beats; else a grid at the tempo; else seconds.
    const line = (t: number, strong: boolean, label: string) => {
      if (t < t0 - 1 || t > t1 + 1) return
      ctx.fillStyle = strong ? lane : faint
      ctx.fillRect(x(t), RULER, 1, height - RULER)
      if (label) { ctx.fillStyle = muted; ctx.fillText(label, x(t) + 3, RULER / 2) }
    }
    if (beats.length) {
      let bar = 0
      for (const b of beats) { if (b.is_downbeat) bar++; line(b.time_sec, b.is_downbeat, b.is_downbeat ? `${bar}` : '') }
    } else {
      const step = bpm ? 60 / bpm : 1
      for (let i = Math.floor(t0 / step); i * step <= Math.min(end, t1 + step); i++) {
        const strong = bpm ? i % 4 === 0 : true
        line(i * step, strong, strong ? (bpm ? `${i / 4 + 1}` : `${i}s`) : '')
      }
    }
    for (let p = lo; p <= hi; p++) {
      if ([1, 3, 6, 8, 10].includes(p % 12)) {
        ctx.fillStyle = 'rgba(0,0,0,0.12)'
        ctx.fillRect(left, yOf(p), w, ROW)
      }
    }
    // The recording, loudest sample per pixel.
    if (peaks) {
      ctx.fillStyle = muted
      const mid = RULER + WAVE / 2
      for (let px = 0; px < w; px++) {
        const a = Math.floor((left + px) / pps * peaks.per_sec), b = Math.max(a + 1, Math.floor((left + px + 1) / pps * peaks.per_sec))
        let v = 0
        for (let i = a; i < b && i < peaks.peaks.length; i++) v = Math.max(v, peaks.peaks[i])
        const h = Math.max(1, v * (WAVE - 6))
        ctx.fillRect(left + px, mid - h / 2, 1, h)
      }
    }

    const block = (x0: number, x1: number, y: number, h: number, label: string, on: boolean, fill: string, alpha = 1) => {
      ctx.fillStyle = fill
      ctx.globalAlpha = alpha
      ctx.fillRect(x0 + 1, y + 2, Math.max(2, x1 - x0 - 2), h - 4)
      ctx.globalAlpha = 1
      if (on) { ctx.strokeStyle = picked; ctx.lineWidth = 2; ctx.strokeRect(x0 + 1, y + 2, Math.max(2, x1 - x0 - 2), h - 4) }
      ctx.save()
      ctx.beginPath(); ctx.rect(x0, y, x1 - x0, h); ctx.clip()
      ctx.fillStyle = ink
      ctx.fillText(label, Math.max(x0, left) + 5, y + h / 2)  // a long span keeps its name in view
      ctx.restore()
    }
    for (const s of draft.sections)
      if (inView(s.start_sec, s.end_sec))
        block(x(s.start_sec), x(s.end_sec), secTop, SECTIONS, s.label || 'section', sel?.id === s.section_id, faint)
    for (const ch of draft.chords) {
      if (!inView(ch.start_sec, ch.end_sec)) continue
      const sure = ch.source === 'human_edit' ? 1 : ch.confidence  // paler = the analysis was less sure
      block(x(ch.start_sec), x(ch.end_sec), chordTop, CHORDS, ch.symbol, sel?.id === ch.chord_id,
            ch.source === 'human_edit' ? edited : found, 0.25 + 0.6 * sure)
    }

    for (const n of draft.notes) {
      if (!inView(n.start_sec, n.start_sec + n.duration_sec)) continue
      const on = sel?.id === n.note_id
      const y = yOf(n.pitch_midi)
      // Fill strength shows how sure the source was; edited notes are solid.
      ctx.globalAlpha = 0.35 + 0.65 * n.confidence
      ctx.fillStyle = n.source === 'human_edit' ? edited : found
      ctx.fillRect(x(n.start_sec), y + 1, Math.max(3, n.duration_sec * pps - 1), ROW - 2)
      ctx.globalAlpha = 1
      if (on) { ctx.strokeStyle = picked; ctx.lineWidth = 2; ctx.strokeRect(x(n.start_sec), y + 1, Math.max(3, n.duration_sec * pps - 1), ROW - 2) }
      if (n.duration_sec * pps > 28) {
        ctx.fillStyle = css('--bg')
        ctx.font = `10px ${FONT}`
        ctx.fillText(noteName(n.pitch_midi), x(n.start_sec) + 3, y + ROW / 2 + 0.5)
        ctx.font = `12px ${FONT}`
      }
    }

    // Tablature under the roll.
    const tabTop = rollTop + (hi - lo + 1) * ROW
    if (instrument.kind === 'harmonica') {
      for (const n of draft.notes) {
        const t = harpTabFor(n.pitch_midi, instrument.key)
        ctx.fillStyle = t ? ink : css('--bend')
        ctx.fillText(t ?? '×', x(n.start_sec), tabTop + tab / 2)
      }
    } else if (instrument.kind === 'guitar') {
      const gap = (tab - 12) / 5
      ctx.strokeStyle = lane
      ctx.lineWidth = 1
      for (let s = 0; s < 6; s++) { ctx.beginPath(); ctx.moveTo(left, tabTop + 6 + s * gap); ctx.lineTo(left + w, tabTop + 6 + s * gap); ctx.stroke() }
      ctx.font = `bold 10px ${FONT}`
      ctx.textAlign = 'center'
      for (const n of draft.notes) {
        const spot = guitarSpot(n.pitch_midi)
        if (!spot) continue
        const [s, f] = spot
        const y = tabTop + 6 + (s - 1) * gap
        ctx.fillStyle = css('--panel')
        ctx.fillRect(x(n.start_sec) - 1, y - 5, String(f).length * 7 + 2, 10)
        ctx.fillStyle = ink
        ctx.fillText(String(f), x(n.start_sec) + String(f).length * 3.5, y + 0.5)
      }
      ctx.textAlign = 'left'
    }

    // Pitch names along the left of what's in view.
    ctx.font = `10px ${FONT}`
    ctx.fillStyle = muted
    for (let p = lo; p <= hi; p++) if (p % 12 === 0 || p === lo) ctx.fillText(noteName(p), left + 2, yOf(p) + ROW / 2)
  })
  const [, redraw] = useState(0)

  // --- pointer and keys ------------------------------------------------------------------------
  const where = (e: React.PointerEvent | React.MouseEvent) => {
    const r = canvas.current!.getBoundingClientRect()  // the canvas stays put while the timeline scrolls under it
    return { px: e.clientX - r.left + (scroller.current?.scrollLeft ?? 0), py: e.clientY - r.top }
  }
  const noteAt = (px: number, py: number) => [...draft.notes].reverse().find((n) =>
    px >= x(n.start_sec) && px <= x(n.start_sec + n.duration_sec) + 3 && py >= yOf(n.pitch_midi) && py < yOf(n.pitch_midi) + ROW)
  const spanAt = <T extends { start_sec: number; end_sec: number }>(list: T[], px: number) =>
    list.find((s) => px >= x(s.start_sec) && px < x(s.end_sec))

  const onPointerDown = (e: React.PointerEvent) => {
    const { px, py } = where(e)
    scroller.current?.focus()
    if (py >= rollTop) {
      const n = noteAt(px, py)
      setSel(n ? { kind: 'note', id: n.note_id } : null)
      if (n) {
        const resize = px > x(n.start_sec + n.duration_sec) - 6
        drag.current = { id: n.note_id, mode: resize ? 'resize' : 'move', x: px, y: py, orig: n, before: draft }
        canvas.current!.setPointerCapture(e.pointerId)
      }
    } else if (py >= chordTop) {
      const c = spanAt(draft.chords, px)
      setSel(c ? { kind: 'chord', id: c.chord_id } : null)
    } else if (py >= secTop) {
      const s = spanAt(draft.sections, px)
      setSel(s ? { kind: 'section', id: s.section_id } : null)
    }
  }
  const onPointerMove = (e: React.PointerEvent) => {
    const d = drag.current
    if (!d) return
    const { px, py } = where(e)
    const dt = (px - d.x) / pps
    const n = d.mode === 'move'
      ? editNote(d.orig, { start_sec: snap(d.orig.start_sec + dt), pitch_midi: Math.max(0, Math.min(127, d.orig.pitch_midi - Math.round((py - d.y) / ROW))) })
      : editNote(d.orig, { duration_sec: Math.max(grid, snap(d.orig.start_sec + d.orig.duration_sec + dt) - d.orig.start_sec) })
    setDraft((cur) => ({ ...cur, notes: cur.notes.map((m) => (m.note_id === d.id ? n : m)) }))
  }
  const onPointerUp = () => {
    const d = drag.current
    drag.current = null
    if (!d) return
    const now = draft.notes.find((n) => n.note_id === d.id)
    const moved = now && (now.start_sec !== d.orig.start_sec || now.pitch_midi !== d.orig.pitch_midi || now.duration_sec !== d.orig.duration_sec)
    if (moved) { setUndo((u) => [...u.slice(-99), d.before]); setStatus('') }
    else setDraft(d.before)  // a plain click: leave the note as it was, source and all
  }

  const onDoubleClick = (e: React.MouseEvent) => {
    const { px, py } = where(e)
    const t = snap((px - GUTTER) / pps)
    if (py >= rollTop) {
      if (noteAt(px, py)) return
      const p = hi - Math.floor((py - rollTop) / ROW)
      if (p < lo || p > hi) return
      const n: Note = { note_id: newId('n'), pitch_midi: p, start_sec: t, duration_sec: bpm ? 60 / bpm : 0.5, cents_offset: 0,
                        velocity: 90, pitch_contour: null, instrument_meta: null, ...EDITED }
      change({ ...draft, notes: [...draft.notes, n].sort((a, b) => a.start_sec - b.start_sec) })
      setSel({ kind: 'note', id: n.note_id })
    } else if (py >= chordTop) {
      const c = spanAt(draft.chords, px)
      const symbol = window.prompt(c ? `Chord at ${t.toFixed(2)} s` : 'New chord (e.g. G, Am7, D/F#)', c?.symbol ?? '')
      if (!symbol?.trim()) return
      const parsed = parseChord(symbol)
      if (!parsed) return setStatus(`"${symbol}" isn't a chord symbol this editor can read. Try G, Am7 or D/F#.`)
      if (c) {
        change({ ...draft, chords: draft.chords.map((x) => x.chord_id === c.chord_id
          ? { ...x, symbol: symbol.trim(), ...parsed, ...EDITED, alternatives: [] } : x) })
      } else {
        const next = draft.chords.filter((x) => x.start_sec > t).sort((a, b) => a.start_sec - b.start_sec)[0]
        const stop = Math.min(next?.start_sec ?? end, t + (bpm ? 4 * 60 / bpm : 2))
        const ch: Chord = { chord_id: newId('ch'), symbol: symbol.trim(), ...parsed, start_sec: t, end_sec: stop, alternatives: [], ...EDITED }
        change({ ...draft, chords: [...draft.chords, ch].sort((a, b) => a.start_sec - b.start_sec) })
      }
    } else if (py >= secTop) {
      const s = spanAt(draft.sections, px)
      const label = window.prompt(s ? 'Section name' : 'New section name (e.g. Verse, Chorus)', s?.label ?? '')
      if (label === null) return
      if (s) change({ ...draft, sections: draft.sections.map((x) => x.section_id === s.section_id ? { ...x, label, ...EDITED } : x) })
      else {
        const next = draft.sections.filter((x) => x.start_sec > t).sort((a, b) => a.start_sec - b.start_sec)[0]
        const sec: Section = { section_id: newId('s'), label, start_sec: t, end_sec: next?.start_sec ?? end, ...EDITED }
        change({ ...draft, sections: [...draft.sections, sec].sort((a, b) => a.start_sec - b.start_sec) })
      }
    }
  }

  const onKeyDown = (e: React.KeyboardEvent) => {
    if ((e.ctrlKey || e.metaKey) && e.key === 'z') {
      e.preventDefault()
      if (!undo.length) return
      setDraft(undo[undo.length - 1])
      setUndo(undo.slice(0, -1))
      return
    }
    if (!sel) return
    if (e.key === 'Delete' || e.key === 'Backspace') {
      e.preventDefault()
      change({ notes: draft.notes.filter((n) => n.note_id !== sel.id), chords: draft.chords.filter((c) => c.chord_id !== sel.id),
               sections: draft.sections.filter((s) => s.section_id !== sel.id) })
      setSel(null)
      return
    }
    const n = sel.kind === 'note' ? draft.notes.find((m) => m.note_id === sel.id) : undefined
    const moves: Record<string, Partial<Note>> = n ? {
      ArrowUp: { pitch_midi: Math.min(127, n.pitch_midi + 1) }, ArrowDown: { pitch_midi: Math.max(0, n.pitch_midi - 1) },
      ArrowLeft: { start_sec: snap(n.start_sec - grid) }, ArrowRight: { start_sec: snap(n.start_sec + grid) },
    } : {}
    if (n && moves[e.key]) {
      e.preventDefault()
      change({ ...draft, notes: draft.notes.map((m) => (m.note_id === n.note_id ? editNote(m, moves[e.key]) : m)) })
    }
  }

  const save = async () => {
    setStatus('Saving…')
    try {
      await api(`/songs/${songId}/tracks/${part.track_id}`, { method: 'PATCH', json: draft })
      setUndo([])
      setStatus('Saved. This part is now marked as checked by you.')
      onSaved()
    } catch (e) {
      setStatus(`Not saved: ${(e as Error).message}`)
    }
  }

  const edits = undo.length
  const checked = part.provenance === 'human_verified'
  return (
    <div className="editor">
      <div className="row">
        <h3>Study {part.track_id}</h3>
        <span className="muted">{checked ? 'Checked by you' : `Found by ${part.algorithm ?? 'analysis'}, not checked yet`}</span>
        <label className="inline">Zoom<select value={pps} onChange={(e) => setPps(+e.target.value)}>
          <option value={40}>Out</option><option value={80}>Normal</option><option value={160}>In</option>
        </select></label>
        <button className="quiet" disabled={!edits} onClick={() => { setDraft(undo[undo.length - 1]); setUndo(undo.slice(0, -1)) }}>Undo</button>
        <button className="quiet" disabled={!edits} onClick={() => { setDraft(pick(part)); setUndo([]); setSel(null) }}>Discard changes</button>
        <button onClick={save} disabled={!edits && checked}>{edits ? `Save ${edits} change${edits > 1 ? 's' : ''}` : 'Mark as checked'}</button>
      </div>
      <div ref={scroller} className="timeline" tabIndex={0} onKeyDown={onKeyDown} onScroll={() => redraw((k) => k + 1)}
           aria-label="Part timeline. Double-click to add a note, chord or section; drag notes to move them, their right edge to resize; arrow keys nudge, Delete removes, Ctrl+Z undoes.">
        <div style={{ width: Math.ceil(x(end)), height }}>
          <canvas ref={canvas} onPointerDown={onPointerDown} onPointerMove={onPointerMove} onPointerUp={onPointerUp}
                  onDoubleClick={onDoubleClick} />
        </div>
      </div>
      <p className="hint">Double-click to add a note, a chord or a section. Drag a note to move it, or its right edge to make it
        longer. Arrow keys nudge the selected note, Delete removes it, Ctrl+Z undoes. Blue notes and chords are ones you changed; paler gold ones the analysis was less sure of.
        {draft.chords.some((c) => c.source !== 'human_edit' && c.confidence < 0.4) && ' Many chords here are pale: check them by ear before relying on them.'}</p>
      {status && <p className={status.startsWith('Not saved') || status.includes("isn't") ? 'error' : 'muted'}>{status}</p>}
    </div>
  )
}

const pick = (t: PartTrack): Draft => ({ notes: t.notes, chords: t.chords, sections: t.sections })
