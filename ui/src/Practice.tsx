import { useEffect, useRef, useState } from 'react'
import { api, type Job, type Lesson, type Song, type Summary } from './api'
import type { SessionTake } from './telemetry'

type Scored = { session_id: string; summary: Summary }
const SKIP_ROLES = new Set(['user_take'])
const pct = (x: number) => `${Math.round(x * 100)}%`
const signedMs = (x: number) => `${x >= 0 ? '+' : '−'}${Math.abs(x).toFixed(0)} ms`

// Song library, scoring of each jam take, and tutor drills (spec §5 practice loop).
export default function Practice({ take, harpKey, onSong }: {
  take: SessionTake | null
  harpKey: string
  onSong: (song: Song | null) => void
}) {
  const [songs, setSongs] = useState<Song[] | null>(null)
  const [apiError, setApiError] = useState('')
  const [songId, setSongId] = useState('')
  const [trackId, setTrackId] = useState('')
  const [instrument, setInstrument] = useState<'harmonica' | 'midi'>('harmonica')
  const [mode, setMode] = useState<'jam_sync' | 'dtw_practice'>('jam_sync')
  const [importing, setImporting] = useState('')
  const [status, setStatus] = useState('')
  const [scored, setScored] = useState<Scored | null>(null)
  const [lesson, setLesson] = useState<Lesson | 'writing' | null>(null)
  const [difficulty, setDifficulty] = useState(2)

  const song = songs?.find((s) => s.song_id === songId) ?? null
  const tracks = song?.tracks.filter((t) => !SKIP_ROLES.has(t.role) && t.notes > 0) ?? []

  const load = (select?: string) =>
    api<Song[]>('/songs').then((list) => {
      setSongs(list)
      setApiError('')
      if (select) setSongId(select)
    }, () => setApiError('f0craft-api is not running. Start it with: uv run python -m api.main'))
  useEffect(() => { load() }, [])

  useEffect(() => {
    onSong(song)
    const melody = tracks.find((t) => t.role === 'melody') ?? tracks[0]
    setTrackId(melody?.track_id ?? '')
  }, [songId, songs])

  // Score each take as it arrives.
  const lastTake = useRef<SessionTake | null>(null)
  useEffect(() => {
    if (!take || take === lastTake.current) return
    lastTake.current = take
    setScored(null)
    setLesson(null)
    if (!song || !trackId) return setStatus('Pick a song and a reference part to score your takes.')
    const userTake = take.takes[instrument]
    if (!userTake) return setStatus(`No ${instrument === 'midi' ? 'MIDI' : 'harmonica'} notes were heard in that take.`)
    setStatus('Scoring…')
    api<Scored>('/sessions', { method: 'POST', json: {
      song_id: song.song_id, reference_track_id: trackId, mode, instrument, user_take: userTake,
      loop_start_sec: take.jam.loop_start_sec, loop_end_sec: take.jam.loop_end_sec || null, end_sec: take.jam.end_sec,
      playback_rate: take.jam.playback_rate,
      telemetry: { compensation_ms: take.compensation_ms, calibrated: take.calibrated },
    } }).then((s) => { setScored(s); setStatus(take.calibrated ? '' : 'Timing is uncorrected: calibrate latency for accurate scores.') },
              (e) => setStatus(`Scoring failed: ${e.message}`))
  }, [take])

  const upload = async (file: File) => {
    const form = new FormData()
    form.append('file', file)
    if (song && /\.(mid|midi)$/i.test(file.name)) form.append('song_id', song.song_id)  // add parts to this song
    setImporting(`Importing ${file.name}…`)
    try {
      const r = await api<{ song_id?: string; job_id?: string }>('/songs/import', { method: 'POST', body: form })
      let id = r.song_id
      if (r.job_id) {
        setImporting(`Analysing ${file.name}. Separating stems and transcribing takes a few minutes.`)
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

  const getLesson = () => {
    setLesson('writing')
    api<Lesson>('/tutor/lesson', { method: 'POST',
      json: { session_id: scored!.session_id, harmonica_key: harpKey, difficulty_level: difficulty } })
      .then(setLesson, (e) => { setLesson(null); setStatus(`Lesson failed: ${e.message}`) })
  }

  if (apiError) return <div className="panel practice"><h2>Practice</h2><p className="error">{apiError}</p></div>

  return (
    <div className="panel practice">
      <h2>Practice</h2>
      <div className="row">
        <label>Song<select value={songId} onChange={(e) => setSongId(e.target.value)}>
          <option value="">{songs?.length ? 'Choose a song' : 'No songs yet'}</option>
          {songs?.map((s) => <option key={s.song_id} value={s.song_id}>{s.title}{s.artist ? `, ${s.artist}` : ''}</option>)}
        </select></label>
        <label>Play along with<select value={trackId} onChange={(e) => setTrackId(e.target.value)} disabled={!tracks.length}>
          {tracks.map((t) => <option key={t.track_id} value={t.track_id}>
            {t.track_id} ({t.notes} notes{t.provenance === 'human_verified' ? ', checked' : ''})</option>)}
        </select></label>
        <label>I'm playing<select value={instrument} onChange={(e) => setInstrument(e.target.value as typeof instrument)}>
          <option value="harmonica">Harmonica</option><option value="midi">MIDI keyboard</option>
        </select></label>
        <label>Timing<select value={mode} onChange={(e) => setMode(e.target.value as typeof mode)}>
          <option value="jam_sync">With the track</option><option value="dtw_practice">At my own pace</option>
        </select></label>
      </div>
      <label className="file">Import a song (audio, MIDI or .f0c)
        <input type="file" accept="audio/*,.mid,.midi,.f0c,.json"
          onChange={(e) => { const f = e.target.files?.[0]; e.target.value = ''; if (f) upload(f) }} /></label>
      {importing && <p className={importing.startsWith('Import failed') ? 'error' : 'muted'}>{importing}</p>}
      {song && !song.audio_path && <p className="hint">This song has no audio. Enter a backing track under Jam along.</p>}

      {status && <p className={/failed/.test(status) ? 'error' : 'muted'} aria-live="polite">{status}</p>}
      {!scored && !status && song && <p className="hint">Press Play, play along, then Stop. Your take is scored when you stop.</p>}
      {scored && <Report s={scored.summary} />}

      {scored && (
        <div className="row">
          <label>Difficulty<select value={difficulty} onChange={(e) => setDifficulty(+e.target.value)}>
            {[1, 2, 3, 4, 5].map((d) => <option key={d}>{d}</option>)}
          </select></label>
          <button onClick={getLesson} disabled={lesson === 'writing'}>
            {lesson === 'writing' ? 'Writing drills…' : 'Get drills for this take'}</button>
        </div>
      )}
      {lesson === 'writing' && <p className="hint">The local model can take a minute or two.</p>}
      {lesson && lesson !== 'writing' && <LessonView l={lesson} harpKey={harpKey} />}
    </div>
  )
}

function Report({ s }: { s: Summary }) {
  const into = s.intonation
  const cents = into ? [into.steady_rms_cents, into.bent_rms_cents].filter((c): c is number => c != null) : []
  return (
    <dl className="report" aria-live="polite">
      <div><dt>Score</dt><dd className="big">{Math.round(s.composite_score)}</dd></div>
      <div><dt>Notes</dt><dd>{s.matched} of {s.reference_notes}</dd>
        <dd className="muted">{s.missed} missed, {s.extra} extra</dd></div>
      <div><dt>Timing</dt><dd>{s.timing_ms.mean == null ? '–' : signedMs(s.timing_ms.mean)}</dd>
        <dd className="muted">{s.timing_ms.mean == null ? '' : s.timing_ms.mean > 0 ? 'late on average' : 'early on average'}</dd></div>
      {into && <div><dt>Pitch</dt><dd>{cents.length ? `±${Math.max(...cents).toFixed(0)} ¢` : '–'}</dd>
        <dd className="muted">{into.bent_rms_cents != null ? `bends ±${into.bent_rms_cents.toFixed(0)} ¢` : 'no bends'}</dd></div>}
      <div><dt>Accuracy</dt><dd>{pct(s.note_accuracy)}</dd></div>
    </dl>
  )
}

function LessonView({ l, harpKey }: { l: Lesson; harpKey: string }) {
  return (
    <div className="lesson">
      <p>{l.feedback}</p>
      {l.drills.length === 0 && <p className="error">No drill passed the tab check. Try again.</p>}
      <ol>
        {l.drills.map((d) => (
          <li key={d.title}>
            <h3>{d.title} <span className="muted">at {Math.round(d.tempo_bpm)} BPM</span></h3>
            <p className="drill-tabs" aria-label={`Tabs for a ${harpKey} harp`}>{d.tabs}</p>
            <p className="muted">{d.instructions}</p>
          </li>
        ))}
      </ol>
      <p className="hint">Every tab is checked against a {harpKey} harp before it is shown
        {l.verification.drills_rejected ? `; ${l.verification.drills_rejected} drill failed and was left out` : ''}.</p>
    </div>
  )
}
