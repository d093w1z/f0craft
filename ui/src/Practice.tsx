import { useEffect, useMemo, useRef, useState, type RefObject } from 'react'
import { api, type Drill, type DrillNote, type Job, type Lesson, type Report, type SessionRow, type Song, type Summary } from './api'
import type { Instrument, Panel } from './App'
import Editor, { type Beat, type PartTrack } from './Editor'
import ProgressView from './Progress'
import { noteName, profile } from './instrument'
import type { CommandResult, JamTag, SessionTake, Telemetry } from './telemetry'

const signedMs = (x: number) => `${x >= 0 ? '+' : '−'}${Math.abs(x).toFixed(0)} ms`
const clock = (sec: number) => `${Math.floor(Math.max(0, sec) / 60)}:${String(Math.floor(Math.max(0, sec) % 60)).padStart(2, '0')}`
const timeOf = (iso: string) => new Date(iso).toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' })
const isDrill = (trackId: string) => trackId.startsWith('drill_')

// What Play plays: the song (or a section of it, once or repeated), or a drill over a click track.
type Target = { kind: 'song' } | { kind: 'drill'; drill: Drill }

const SPEEDS = [0.5, 0.6, 0.7, 0.75, 0.8, 0.9, 1, 1.1, 1.25]  // the engine plays 0.5x to 1.25x, pitch kept
const ON_TIME_MS = 30  // the take report's hit window, so live and report agree
type Global = {
  tempo: { bpm: number; confidence: number; source: string; alternatives: { bpm: number }[] } | null
  key: { root: string; mode: string; confidence: number; source: string } | null
  time_signature: { numerator: number; denominator: number; confidence: number } | null
}
type SongDoc = { metadata: { duration_sec: number; source_type: string }; global_analysis: Global; tracks: (PartTrack & { beats: Beat[] })[] }

// Parts by what they are, not by their track ids.
const STEM: Record<string, string> = { vocals: 'Vocals', bass: 'Bass', other: 'Other instruments' }
const partName = (t: { track_id: string; instrument: string; provenance: string; notes: number }) =>
  `${STEM[t.instrument] ? `${STEM[t.instrument]}, transcribed` : t.track_id} (${t.notes} notes${t.provenance === 'human_verified' ? ', checked' : ''})`

type Pending = { id: string; label: string; state: 'scoring' | 'failed' | 'unheard'; detail: string }

export default function Practice({ connected, panel, latest, instrument, send, take, result }: {
  connected: boolean
  panel: Panel | null
  latest: RefObject<Telemetry | null>
  instrument: Instrument
  send: (action: string, params?: object) => void
  take: SessionTake | null
  result: CommandResult | null
}) {
  const [songs, setSongs] = useState<Song[] | null>(null)
  const [apiError, setApiError] = useState('')
  const [songId, setSongId] = useState(() => localStorage.getItem('f0craft.song') ?? '')
  const [trackId, setTrackId] = useState('')
  const [mode, setMode] = useState<'jam_sync' | 'dtw_practice'>('jam_sync')
  const [section, setSection] = useState({ from: 0, to: 0, repeat: false, click: false, bpm: 0 })
  const [speed, setSpeed] = useState(1)  // playback rate, pitch kept: 0.5 = half speed
  const [preparing, setPreparing] = useState('')
  const [part, setPart] = useState<PartTrack | null>(null)  // the part played along with, in full
  const [duration, setDuration] = useState(0)
  const [doc, setDoc] = useState<SongDoc | null>(null)
  const [editing, setEditing] = useState(false)
  const [partVersion, setPartVersion] = useState(0)  // bumped after an edit is saved
  const [audioPath, setAudioPath] = useState('')
  const [importing, setImporting] = useState('')
  const [target, setTarget] = useState<Target>({ kind: 'song' })
  const [history, setHistory] = useState<SessionRow[]>([])
  const [pending, setPending] = useState<Pending[]>([])
  const [selected, setSelected] = useState('')
  const [reports, setReports] = useState<Record<string, Report>>({})
  const [lessons, setLessons] = useState<Record<string, Lesson | 'writing' | string>>({})  // string: error
  const [drillTitles, setDrillTitles] = useState<Record<string, string>>({})
  const [difficulty, setDifficulty] = useState(2)

  const song = songs?.find((s) => s.song_id === songId) ?? null
  const parts = song?.tracks.filter((t) => t.role !== 'user_take' && !isDrill(t.track_id) && t.notes > 0) ?? []
  const prof = profile(instrument.kind)
  const playing = !!panel && panel.transport_state !== 'stopped'
  const [playError, setPlayError] = useState('')

  // --- library -------------------------------------------------------------------------------
  const load = (select?: string) =>
    api<Song[]>('/songs').then((list) => {
      setSongs(list)
      setApiError('')
      if (select) setSongId(select)
    }, () => setApiError('f0craft-api is not running. Start it with: uv run python -m api.main'))
  useEffect(() => { load() }, [])

  const loadHistory = (id = songId) =>
    id ? api<SessionRow[]>(`/sessions?song_id=${id}`).then(setHistory, () => {}) : setHistory([])

  useEffect(() => {
    localStorage.setItem('f0craft.song', songId)
    if (!song) return
    const melody = parts.find((t) => t.role === 'melody') ?? parts[0]
    setTrackId(melody?.track_id ?? '')
    setSection({ from: 0, to: 0, repeat: false, click: false, bpm: song.bpm ? Math.round(song.bpm) : 0 })
    setAudioPath('')
    setTarget({ kind: 'song' })
    setSelected('')
    loadHistory(song.song_id)
  }, [songId, !!songs])  // a new song, or the first list: not every reload (saving an edit reloads it)

  useEffect(() => {
    if (!songId) return setDoc(null)
    api<SongDoc>(`/songs/${songId}`).then((d) => {
      setDoc(d)
      setDuration(d.metadata.duration_sec)
    }, () => setDoc(null))
  }, [songId, partVersion])
  // The song's own sections, chords and beats: on an imported recording they sit on the analysis
  // track, not on the transcribed parts.
  const lanes = doc?.tracks.find((t) => t.chords.length || t.sections.length || t.beats.length) ?? null
  useEffect(() => {
    const t = doc?.tracks.find((x) => x.track_id === trackId) ?? null
    // A part without its own sections and chords is studied over the song's.
    setPart(t && lanes && !t.chords.length && !t.sections.length ? { ...t, chords: lanes.chords, sections: lanes.sections } : t)
  }, [doc, trackId])

  // --- each take: score it as soon as the engine hands it in ---------------------------------
  const lastTake = useRef<SessionTake | null>(null)
  useEffect(() => {
    if (!take || take === lastTake.current) return
    lastTake.current = take
    const tag = take.tag as JamTag | null
    const id = crypto.randomUUID()
    const label = tag?.kind === 'drill' ? `Drill: ${tag.title}` : 'New take'
    if (!tag || take.passes === 0) return  // stopped during the count-in, or a jam started elsewhere
    const heard = profile(take.instrument.kind).input === 'midi' ? take.takes.midi : take.takes.audio
    if (!heard) {
      setPending((p) => [{ id, label, state: 'unheard',
        detail: prof.input === 'midi' ? 'No MIDI notes came in. Is the keyboard connected?'
          : 'No notes were heard. Check the mic level and that the right instrument is chosen.' }, ...p])
      return
    }
    setPending((p) => [{ id, label, state: 'scoring', detail: 'Scoring…' }, ...p])
    api<{ session_id: string; report: Report }>('/sessions', { method: 'POST', json: {
      song_id: tag.song_id, reference_track_id: tag.track_id, mode: tag.kind === 'drill' ? 'jam_sync' : mode,
      instrument: profile(take.instrument.kind).input === 'midi' ? 'midi' : 'audio', user_take: heard,
      // the region played, repeated or not: only its notes are expected
      loop_start_sec: take.jam.loop_start_sec, loop_end_sec: take.jam.loop_end_sec,
      end_sec: take.jam.end_sec, playback_rate: take.jam.playback_rate,
      telemetry: { compensation_ms: take.compensation_ms, calibrated: take.calibrated, passes: take.passes,
                   reason: take.reason, instrument: take.instrument },
    } }).then((s) => {
      setPending((p) => p.filter((x) => x.id !== id))
      setReports((r) => ({ ...r, [s.session_id]: s.report }))
      setSelected(s.session_id)
      if (tag.song_id === songId) loadHistory()
    }, (e) => setPending((p) => p.map((x) => x.id === id ? { ...x, state: 'failed', detail: `Scoring failed: ${e.message}` } : x)))
  }, [take])

  // --- selected take: its report and lesson --------------------------------------------------
  const row = history.find((h) => h.session_id === selected)
  useEffect(() => {
    if (!selected || reports[selected]) return
    api<{ report: Report }>(`/sessions/${selected}/report`).then((r) => setReports((x) => ({ ...x, [selected]: r.report })), () => {})
  }, [selected])
  useEffect(() => {
    const lid = row?.lesson_id
    if (!lid || lessons[selected]) return
    api<Lesson>(`/lessons/${lid}`).then((l) => keepLesson(selected, l), () => {})
  }, [row?.lesson_id, selected])

  const keepLesson = (sessionId: string, l: Lesson) => {
    setLessons((x) => ({ ...x, [sessionId]: l }))
    setDrillTitles((t) => ({ ...t, ...Object.fromEntries(l.drills.map((d) => [d.track.track_id, d.title])) }))
  }

  const getLesson = (sessionId: string) => {
    setLessons((x) => ({ ...x, [sessionId]: 'writing' }))
    api<Lesson>('/tutor/lesson', { method: 'POST',
      json: { session_id: sessionId, instrument: instrument.kind, key: instrument.key, difficulty_level: difficulty } })
      .then((l) => { keepLesson(sessionId, l); loadHistory() },
            (e) => setLessons((x) => ({ ...x, [sessionId]: `Drills failed: ${e.message}` })))
  }

  // --- transport -----------------------------------------------------------------------------
  const play = async () => {
    if (!song) return
    setPlayError('')
    if (target.kind === 'drill') {
      const d = target.drill
      const end = Math.max(...d.track.notes.map((n) => n.start_sec + n.duration_sec))
      send('start_jam', { duration_sec: end + 60 / d.tempo_bpm, metronome_enabled: true, bpm: d.tempo_bpm, playback_rate: speed,
                          tag: { kind: 'drill', song_id: song.song_id, track_id: d.track.track_id, title: d.title } })
    } else {
      // The song's recording, else your own backing track, else the part played by a synth.
      let path = song.audio_path ?? audioPath.trim()
      if (!path) {
        try {
          path = (await api<{ audio_path: string }>(`/songs/${song.song_id}/tracks/${trackId}/guide`, { method: 'POST' })).audio_path
        } catch (e) {
          return setPlayError(`Could not make the guide track: ${(e as Error).message}`)
        }
      }
      if (speed !== 1) {
        setPreparing(`Preparing the song at ${Math.round(speed * 100)}%…`)
        try {
          path = (await api<{ audio_path: string }>('/stretch', { method: 'POST', json: { audio_path: path, rate: speed } })).audio_path
        } catch (e) {
          return setPlayError(`Could not change the speed: ${(e as Error).message}`)
        } finally {
          setPreparing('')
        }
      }
      send('start_jam', { audio_path: path, loop_start_sec: section.from, loop_end_sec: section.to, loop: section.repeat,
                          playback_rate: speed,
                          metronome_enabled: section.click && section.bpm > 0, bpm: section.bpm,
                          tag: { kind: 'song', song_id: song.song_id, track_id: trackId } })
    }
  }

  const upload = async (file: File) => {
    const form = new FormData()
    form.append('file', file)
    if (song && /\.(mid|midi)$/i.test(file.name)) form.append('song_id', song.song_id)  // add parts to this song
    setImporting(`Importing ${file.name}…`)
    try {
      const r = await api<{ song_id?: string; job_id?: string }>('/songs/import', { method: 'POST', body: form })
      let id = r.song_id
      if (r.job_id) {
        setImporting(`Analysing ${file.name}. Separating instruments and transcribing takes a few minutes.`)
        for (;;) {
          await new Promise((ok) => setTimeout(ok, 2000))
          const job = await api<Job>(`/jobs/${r.job_id}`)
          if (job.state === 'failed') throw new Error(job.error ?? 'analysis failed')
          if (job.state === 'done') { id = job.song_id!; break }
        }
      }
      setImporting('')
      await load(id)
    } catch (e) {
      setImporting(`Import failed: ${(e as Error).message}`)
    }
  }

  // Take labels: song takes numbered in the order they were played; drill takes by drill title.
  const numbered = useMemo(() => {
    const songTakes = history.filter((h) => !isDrill(h.reference_track_id)).reverse()
    return new Map(songTakes.map((h, i) => [h.session_id, i + 1]))
  }, [history])
  const labelOf = (h: SessionRow) => isDrill(h.reference_track_id)
    ? `Drill: ${drillTitles[h.reference_track_id] ?? 'practice'}` : `Take ${numbered.get(h.session_id)}`

  if (apiError) return <section className="panel practice"><h2>Practice</h2><p className="error">{apiError}</p></section>

  // Drills are written for one instrument: offer new ones after switching to another.
  const forThisInstrument = (l: Lesson | string | undefined) => typeof l === 'object' && l.instrument.kind === instrument.kind
    && (instrument.kind !== 'harmonica' || l.instrument.key === instrument.key)
  const report = reports[selected]
  const lesson = lessons[selected]
  // Why Play is unavailable, if it is: said next to the button rather than left to guess.
  const blocked = !connected ? 'Start f0craft-rt to play.' : target.kind === 'song' && !trackId ? 'This song has no part to play along with.' : ''

  return (
    <section className="panel practice" aria-label="Practice">
      <div className="row">
        <h2>Practice</h2>
        <label className="inline">Song<select value={songId} onChange={(e) => setSongId(e.target.value)} disabled={playing}>
          <option value="">{songs?.length ? 'Choose a song' : songs ? 'No songs yet' : 'Loading…'}</option>
          {songs?.map((s) => <option key={s.song_id} value={s.song_id}>{s.title}{s.artist ? `, ${s.artist}` : ''}</option>)}
        </select></label>
        {song && <label className="inline">Part<select value={trackId} onChange={(e) => setTrackId(e.target.value)}
          disabled={playing || !parts.length}>
          {parts.map((t) => <option key={t.track_id} value={t.track_id}>
            {partName(t)}</option>)}
        </select></label>}
        {song && <label className="inline">Timing<select value={mode} onChange={(e) => setMode(e.target.value as typeof mode)} disabled={playing}>
          <option value="jam_sync">With the track</option><option value="dtw_practice">At my own pace</option>
        </select></label>}
        <label className="file">Import a song<input type="file" accept="audio/*,.mid,.midi,.f0c,.json" disabled={playing}
          onChange={(e) => { const f = e.target.files?.[0]; e.target.value = ''; if (f) upload(f) }} /></label>
      </div>
      {importing && <p className={importing.startsWith('Import failed') ? 'error' : 'muted'}>{importing}</p>}
      {song && doc?.metadata.source_type === 'audio_file' && <AnalysisLine g={doc.global_analysis} lanes={lanes} />}
      {!song && songs && <p className="hint">Choose a song, or import one: audio is transcribed for you, MIDI and
        .f0c files are read as they are.</p>}

      {song && (
        <Transport target={target} song={song} panel={panel} latest={latest} section={section} setSection={setSection}
          audioPath={audioPath} setAudioPath={setAudioPath} blocked={preparing || blocked} playError={playError} play={play}
          speed={speed} setSpeed={setSpeed} expected={target.kind === 'drill' ? target.drill.track.notes : part?.notes ?? []}
          stop={() => send('stop_jam')} back={() => setTarget({ kind: 'song' })} result={result} instrument={instrument} />
      )}

      {song && part && target.kind === 'song' && (editing
        ? <>
            <Editor songId={song.song_id} part={part} bpm={song.bpm} duration={duration} instrument={instrument}
              beats={lanes?.beats ?? []} hasAudio={!!song.audio_path}
              onSaved={() => { setPartVersion((v) => v + 1); load(song.song_id) }} />
            <button className="quiet" onClick={() => setEditing(false)}>Close the editor</button>
          </>
        : <button className="quiet" onClick={() => setEditing(true)} disabled={playing}>Study and edit this part</button>)}

      {song && <ProgressView songId={song.song_id} refresh={history.length} onLevel={setDifficulty} />}

      {song && (
        <div className="results">
          <ol className="takes" aria-label="Takes">
            {pending.map((p) => (
              <li key={p.id} className={`take ${p.state}`}>
                <span className="take-name">{p.label}</span>
                <span className={p.state === 'scoring' ? 'muted' : 'error'}>{p.detail}</span>
              </li>
            ))}
            {history.map((h) => (
              <li key={h.session_id}>
                <button className={`take${h.session_id === selected ? ' selected' : ''}`} onClick={() => setSelected(h.session_id)}
                  aria-pressed={h.session_id === selected}>
                  <span className="take-name">{labelOf(h)}</span>
                  <span className="muted">{timeOf(h.created_at)}</span>
                  <span className="take-score">{Math.round(h.composite_score)}</span>
                </button>
              </li>
            ))}
            {!pending.length && !history.length && <li className="muted">Your takes appear here. Press Play, play along, and
              each take is scored when the song ends or you stop.</li>}
          </ol>

          <div className="take-detail">
            {row && report ? (
              <>
                <h3>{labelOf(row)} <span className="muted">at {timeOf(row.created_at)}</span></h3>
                <ReportView r={report} audio={report.instrument !== 'midi'} />
                {!isDrill(row.reference_track_id) && lesson !== 'writing' && !forThisInstrument(lesson) && (
                  <div className="row">
                    <label className="inline">Difficulty<select value={difficulty} onChange={(e) => setDifficulty(+e.target.value)}>
                      {[1, 2, 3, 4, 5].map((d) => <option key={d}>{d}</option>)}
                    </select></label>
                    <button onClick={() => getLesson(row.session_id)}>Get {prof.label.toLowerCase()} drills</button>
                    {typeof lesson === 'string' && lesson !== 'writing' && <p className="error">{lesson}</p>}
                  </div>
                )}
                {lesson === 'writing' && <p className="muted" aria-live="polite">Writing drills. The local model takes about a minute.</p>}
                {lesson && typeof lesson === 'object' && (
                  <LessonView l={lesson} practising={target.kind === 'drill' ? target.drill.track.track_id : ''}
                    onPractise={(d) => setTarget({ kind: 'drill', drill: d })} busy={playing} />
                )}
              </>
            ) : selected ? <p className="muted">Loading…</p> : <p className="muted">Choose a take to see how it went.</p>}
          </div>
        </div>
      )}
    </section>
  )
}

const pct = (x: number) => `${Math.round(100 * x)}%`

// What the analysis found for a recording, each with how sure it was: estimates, not facts.
function AnalysisLine({ g, lanes }: { g: Global; lanes: { chords: unknown[]; sections: unknown[] } | null }) {
  const alt = g.tempo?.alternatives.map((a) => Math.round(a.bpm)).filter((b) => b !== Math.round(g.tempo!.bpm))
  return (
    <p className="analysis">
      Analysis found{' '}
      {g.key && <><b>{g.key.root} {g.key.mode}</b> <span className="muted">({pct(g.key.confidence)} sure)</span>, </>}
      {g.tempo && <><b>{Math.round(g.tempo.bpm)} BPM</b> <span className="muted">
        ({pct(g.tempo.confidence)} sure{alt?.length ? `, or ${alt.join(' or ')}` : ''})</span>, </>}
      {g.time_signature && <><b>{g.time_signature.numerator}/{g.time_signature.denominator}</b>{' '}
        <span className="muted">({pct(g.time_signature.confidence)} sure)</span>, </>}
      {lanes ? `${lanes.chords.length} chord changes and ${lanes.sections.length} sections` : 'no chords or sections'}.
      <span className="muted"> Study a part to see and fix them.</span>
    </p>
  )
}

// The bar under the song picker: Play/Stop, where the jam is, and its options. A drill shows its
// notes instead, with the one to play now highlighted as the click counts through it.
function Transport({ target, song, panel, latest, section, setSection, audioPath, setAudioPath, blocked, playError, play, stop, back,
                     result, instrument, speed, setSpeed, expected }: {
  target: Target
  song: Song
  panel: Panel | null
  latest: RefObject<Telemetry | null>
  section: { from: number; to: number; repeat: boolean; click: boolean; bpm: number }
  setSection: (s: { from: number; to: number; repeat: boolean; click: boolean; bpm: number }) => void
  audioPath: string
  setAudioPath: (p: string) => void
  blocked: string
  playError: string
  play: () => void
  stop: () => void
  back: () => void
  result: CommandResult | null
  instrument: Instrument
  speed: number
  setSpeed: (s: number) => void
  expected: DrillNote[]
}) {
  const timing = useRef<HTMLSpanElement>(null)
  const fill = useRef<HTMLDivElement>(null)
  const time = useRef<HTMLSpanElement>(null)
  const tokens = useRef<(HTMLSpanElement | null)[]>([])
  const jam = panel?.jam ?? null
  const playing = !!panel && panel.transport_state !== 'stopped'
  const drill = target.kind === 'drill' ? target.drill : null

  // Progress and the drill cursor move every frame from the latest telemetry, outside React.
  useEffect(() => {
    let raf = 0
    let current = -1
    const frame = () => {
      raf = requestAnimationFrame(frame)
      const j = latest.current?.jam
      const len = j ? j.region_end_sec - j.region_start_sec : 0
      const pos = j ? (j.loop ? ((j.elapsed_sec % len) + len) % len : Math.min(j.elapsed_sec, len)) : 0
      if (fill.current) fill.current.style.width = j && j.elapsed_sec > 0 ? `${(100 * pos) / len}%` : '0%'
      if (time.current) time.current.textContent = j ? `${clock(j.elapsed_sec > 0 ? pos : 0)} / ${clock(len)}` : ''
      if (drill) {
        const t = j?.elapsed_sec ?? -1
        const idx = drill.track.notes.findIndex((n) => t >= n.start_sec && t < n.start_sec + n.duration_sec)
        if (idx !== current) {
          tokens.current[current]?.classList.remove('now')
          tokens.current[idx]?.classList.add('now')
          current = idx
        }
      }
    }
    raf = requestAnimationFrame(frame)
    return () => cancelAnimationFrame(raf)
  }, [drill, latest])

  // Early / on time / late for each note as it starts, against the part's note of that pitch
  // nearest it in song time; said in played milliseconds, which is what the player feels.
  useEffect(() => {
    let raf = 0
    let lastSample = -1
    let cand: { note: number | null; at: number | null; judged: boolean } = { note: null, at: null, judged: true }
    const seen = new Set<number>()
    const show = (pitch: number, at: number | null, rate: number) => {
      const el = timing.current
      if (!el || at === null) return
      const near = expected.filter((n) => n.pitch_midi === pitch && Math.abs(n.start_sec - at) < 0.4)
        .sort((a, b) => Math.abs(a.start_sec - at) - Math.abs(b.start_sec - at))[0]
      if (!near) return
      const ms = Math.round(((at - near.start_sec) * 1000) / rate)
      el.textContent = Math.abs(ms) <= ON_TIME_MS ? 'On time' : ms < 0 ? `Early ${-ms} ms` : `Late ${ms} ms`
      el.className = `timing ${Math.abs(ms) <= ON_TIME_MS ? 'on' : ms < 0 ? 'early' : 'late'}`
    }
    const frame = () => {
      raf = requestAnimationFrame(frame)
      const t = latest.current
      if (!t?.jam) {
        seen.clear()
        if (timing.current) { timing.current.textContent = ''; timing.current.className = 'timing' }
        return
      }
      const rate = t.jam.playback_rate || 1
      for (const n of t.active_midi_notes) {
        if (seen.has(n.on_sample)) continue
        seen.add(n.on_sample)
        show(n.note, n.song_time_sec, rate)
      }
      const a = t.audio_input
      if (a && a.sample_index !== lastSample) {
        lastSample = a.sample_index
        // A note starts at its first frame but is judged once the next frame agrees, so a
        // one-frame glitch (an attack heard an octave off) doesn't count as a note.
        const note = a.pitched && a.midi_float !== null ? Math.round(a.midi_float) : null
        if (note !== cand.note) cand = { note, at: a.aligned_song_time_sec, judged: false }
        else if (!cand.judged && note !== null) {
          cand.judged = true
          show(note, cand.at, rate)
        }
      }
    }
    raf = requestAnimationFrame(frame)
    return () => cancelAnimationFrame(raf)
  }, [expected, latest])

  const beat = jam?.bpm ? 60 / jam.bpm : 0
  const state = !jam ? '' : jam.elapsed_sec < 0
    ? (beat ? `Count-in ${Math.ceil(-jam.elapsed_sec / beat)}` : 'Starting…')
    : jam.finished ? 'Finishing…' : jam.loop ? `Pass ${jam.pass}` : ''
  const words = drill?.notation.split(' ') ?? []

  return (
    <div className={`transport${playing ? ' running' : ''}`}>
      {drill && (
        <div className="row">
          <h3>Drill: {drill.title} <span className="muted">at {Math.round(drill.tempo_bpm)} BPM, one bar of clicks first</span></h3>
          {!playing && <button className="quiet" onClick={back}>Back to the song</button>}
        </div>
      )}
      <div className="row bar">
        {playing ? <button onClick={stop}>Stop</button>
          : <button onClick={play} disabled={!!blocked}>{drill ? 'Play drill' : 'Play'}</button>}
        <div className="progress" aria-hidden="true"><div ref={fill} /></div>
        <span ref={time} className="time" />
        <span className="transport-state" aria-live="polite">{state}</span>
        <span ref={timing} className="timing" aria-live="polite" />
        <label className="inline">Speed<select value={speed} disabled={playing} onChange={(e) => setSpeed(+e.target.value)}>
          {SPEEDS.map((v) => <option key={v} value={v}>{Math.round(v * 100)}%</option>)}
        </select></label>
      </div>
      {drill && (
        <p className="drill-sheet" aria-label={`Notes: ${drill.notation}`}>
          {words.map((w, i) => <span key={i} ref={(el) => { tokens.current[i] = el }}>{w}</span>)}
        </p>
      )}
      {!drill && (
        <div className="row">
          <label>Section from (s)<input type="number" min={0} step={0.5} value={section.from} disabled={playing}
            onChange={(e) => setSection({ ...section, from: +e.target.value })} /></label>
          <label>to (s, 0 = end)<input type="number" min={0} step={0.5} value={section.to} disabled={playing}
            onChange={(e) => setSection({ ...section, to: +e.target.value })} /></label>
          <label className="check"><input type="checkbox" checked={section.repeat} disabled={playing}
            onChange={(e) => setSection({ ...section, repeat: e.target.checked })} />Repeat until I stop</label>
          <label className="check"><input type="checkbox" checked={section.click} disabled={playing}
            onChange={(e) => setSection({ ...section, click: e.target.checked })} />Click track</label>
          {section.click && <label>BPM<input type="number" min={20} max={300} value={section.bpm} disabled={playing}
            onChange={(e) => setSection({ ...section, bpm: +e.target.value })} /></label>}
        </div>
      )}
      {!drill && !song.audio_path && (
        <label>This song has no recording, so Play plays the part with a simple synth. To play along with a recording
          instead, give its path (optional)<input value={audioPath} placeholder="/home/you/music/song.flac"
          disabled={playing} onChange={(e) => setAudioPath(e.target.value)} /></label>
      )}
      {blocked && !playing && <p className="muted">{blocked}</p>}
      {playError && <p className="error">{playError}</p>}
      {result && !result.ok && result.action !== 'set_instrument' && <p className="error">{result.action.replace('_', ' ')}: {result.detail}</p>}
      {!playing && instrument.kind === 'keyboard' && <p className="hint">Takes are recorded from your MIDI keyboard.</p>}
    </div>
  )
}

function ReportView({ r, audio }: { r: Report; audio: boolean }) {
  const s: Summary = r.summary
  const into = s.intonation
  // Looped takes: reference ids carry the pass, n_0003#2.
  const passes = new Map<number, { hit: number; all: number }>()
  for (const n of r.notes) {
    const k = Number(n.ref_note_id.split('#')[1] ?? 1)
    const p = passes.get(k) ?? { hit: 0, all: 0 }
    p.all++
    if (n.status === 'matched') p.hit++
    passes.set(k, p)
  }
  const tol = 30
  return (
    <>
      <dl className="report">
        <div><dt>Score</dt><dd className="big">{Math.round(s.composite_score)}</dd></div>
        <div><dt>Notes</dt><dd>{s.matched} of {s.reference_notes}</dd>
          <dd className="muted">{s.missed} missed, {s.extra} extra</dd></div>
        <div><dt>Timing</dt><dd>{s.timing_ms.mean == null ? 'none' : signedMs(s.timing_ms.mean)}</dd>
          <dd className="muted">{s.timing_ms.mean == null ? '' : Math.abs(s.timing_ms.mean) < 15 ? 'on the beat'
            : s.timing_ms.mean > 0 ? 'late on average' : 'early on average'}</dd></div>
        {audio && into && <div><dt>Pitch</dt>
          <dd>{into.steady_rms_cents == null ? 'none' : `±${into.steady_rms_cents.toFixed(0)} ¢`}</dd>
          <dd className="muted">{into.bent_rms_cents != null ? `bends ±${into.bent_rms_cents.toFixed(0)} ¢` : 'average error'}</dd></div>}
      </dl>
      {passes.size > 1 && (
        <p className="muted">{[...passes].map(([k, p]) => `Pass ${k}: ${p.hit} of ${p.all}`).join('. ')}.</p>
      )}
      <div className="strip" role="img" aria-label={`${s.matched} of ${s.reference_notes} notes played; each note in order`}>
        {r.notes.slice(0, 400).map((n, i) => {
          const off = n.timing_offset_ms ?? 0
          const cls = n.status === 'missed' ? 'missed' : Math.abs(off) <= tol ? 'hit' : off > 0 ? 'late' : 'early'
          const what = n.status === 'missed' ? 'missed' : `${signedMs(off)}${n.cents_error != null ? `, ${n.cents_error.toFixed(0)} ¢` : ''}`
          return <span key={i} className={cls} title={`${noteName(n.pitch_midi)} at ${n.ref_start_sec.toFixed(1)} s: ${what}`} />
        })}
      </div>
      <p className="legend"><span className="hit" /> on time <span className="early" /> early <span className="late" /> late
        <span className="missed" /> missed</p>
    </>
  )
}

function LessonView({ l, practising, onPractise, busy }: {
  l: Lesson; practising: string; onPractise: (d: Drill) => void; busy: boolean
}) {
  const what = l.instrument.notation ?? 'note name'
  return (
    <div className="lesson">
      <p>{l.feedback}</p>
      {l.drills.length === 0 && <p className="error">No drill passed the check. Ask again.</p>}
      <ol>
        {l.drills.map((d) => (
          <li key={d.track.track_id}>
            <h4>{d.title} <span className="muted">at {Math.round(d.tempo_bpm)} BPM</span></h4>
            <p className="drill-tabs">{d.notation}</p>
            <p className="muted">{d.instructions}</p>
            <button className={practising === d.track.track_id ? 'quiet' : ''} disabled={busy}
              onClick={() => onPractise(d)}>{practising === d.track.track_id ? 'Ready above' : 'Practise this drill'}</button>
          </li>
        ))}
      </ol>
      <p className="hint">Each {what} was checked against the instrument before it was shown
        {l.verification.drills_rejected ? `; ${l.verification.drills_rejected} drill failed and was left out` : ''}.</p>
    </div>
  )
}
