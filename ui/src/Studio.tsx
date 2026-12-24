// The studio (spec §6.1.2-4): transport across the top, the song browser on the left, the
// arrangement in the middle, and a dock with takes, the coach and progress along the bottom.
import { useEffect, useMemo, useRef, useState, type RefObject } from 'react'
import { api, API_URL, ApiError, serverAway, type Drill, type Job, type Lesson, type Report, type SessionRow, type Song } from './api'
import type { Instrument, Panel, Readout, StudioPart } from './App'
import Arrangement, { type Beat, type Loop, type PartTrack } from './Arrangement'
import { barFrom } from './bars'
import EditDialog, { type Editing } from './EditDialog'
import ImportDoc, { importProgress, importStatus, type Import } from './ImportDoc'
import { stateColor } from './draw'
import { surer } from './live'
import { harpExpected, profile, PROFILES } from './instrument'
import ProgressView from './Progress'
import { partColor, partSwatch } from './theme'
import { LessonView, marksOf, ON_TIME_MS, ReportView } from './Review'
import { Value } from './Value'
import { openMenu, toast, useCommands } from './commands'
import { jamSongTime, type CommandResult, type JamTag, type SessionTake, type Telemetry } from './telemetry'

const clock = (sec: number) => `${Math.floor(Math.max(0, sec) / 60)}:${String(Math.floor(Math.max(0, sec) % 60)).padStart(2, '0')}`
const timeOf = (iso: string) => {  // with the day, unless it was today
  const d = new Date(iso), time = { hour: '2-digit', minute: '2-digit' } as const
  return d.toDateString() === new Date().toDateString() ? d.toLocaleTimeString([], time) : d.toLocaleString([], { day: 'numeric', month: 'short', ...time })
}
const isDrill = (trackId: string) => trackId.startsWith('drill_')
const pct = (x: number) => `${Math.round(100 * x)}%`

// What Play plays: the song (or a stretch of it, once or looped), or a drill over a click track.
type Target = { kind: 'song' } | { kind: 'drill'; drill: Drill }
type Pending = { id: string; label: string; state: 'scoring' | 'failed' | 'unheard'; detail: string }
type Global = {
  tempo: { bpm: number; confidence: number; source: string; alternatives: { bpm: number }[] } | null
  key: { root: string; mode: string; confidence: number; source: string } | null
  time_signature: { numerator: number; denominator: number; confidence: number } | null
}
type SongDoc = { metadata: { duration_sec: number; source_type: string }; global_analysis: Global; tracks: (PartTrack & { beats: Beat[] })[] }

const STEM: Record<string, string> = { vocals: 'Vocals', bass: 'Bass', guitar: 'Guitar', piano: 'Piano', other: 'Other instruments' }
const METHOD: Record<string, string> = { 'htdemucs+basic_pitch': 'Basic Pitch', 'htdemucs+pyin': 'pitch tracker' }
const partName = (t: { track_id: string; instrument: string; algorithm?: string | null }) =>
  STEM[t.instrument] ? `${STEM[t.instrument]}, transcribed${t.algorithm && METHOD[t.algorithm] ? ` by ${METHOD[t.algorithm]}` : ''}` : t.track_id
type DockTab = 'takes' | 'coach' | 'progress'
// On a song with a recording, Play also plays the shown part by a synth, and a crossfader sets
// how much of each you hear (0 = the recording, 1 = the part), live: to check a transcription by
// ear against the music. Equal-power, so the middle is as loud as either end.
const mixOf = (fade: number) => ({ recording: Math.cos((fade * Math.PI) / 2), part: Math.sin((fade * Math.PI) / 2) })

export default function Studio({ hidden, connected, panel, latest, instrument, send, takes, result, readout, part: partRef }: {
  hidden: boolean
  connected: boolean
  panel: Panel | null
  latest: RefObject<Telemetry | null>
  instrument: Instrument
  send: (action: string, params?: object) => void
  takes: SessionTake[]
  result: CommandResult | null
  readout: Readout
  part: RefObject<StudioPart>  // set to the part shown, for the Live keyboard
}) {
  const [songs, setSongs] = useState<Song[] | null>(null)
  const [apiError, setApiError] = useState('')
  const [away, setAway] = useState('')  // why the server's library is shown from copies
  const [songId, setSongId] = useState(() => localStorage.getItem('f0craft.song') ?? '')
  const [trackId, setTrackId] = useState('')
  const [mode, setMode] = useState<'jam_sync' | 'dtw_practice'>('jam_sync')
  const [loop, setLoop] = useState<Loop>({ from: 0, to: 0 })
  const [repeat, setRepeat] = useState(false)
  const [click, setClick] = useState(false)
  const [clickBpm, setClickBpm] = useState(0)
  const [countIn, setCountIn] = useState(() => localStorage.getItem('f0craft.countIn') !== '0')
  const [fade, setFade] = useState(() => Number(localStorage.getItem('f0craft.fade') ?? 0))
  const [speed, setSpeed] = useState(1)  // playback rate, pitch kept: 0.5 = half speed
  const [preparing, setPreparing] = useState('')
  const prep = useRef<AbortController | null>(null)  // the request for the recording before Play, to cancel it
  const [doc, setDoc] = useState<SongDoc | null>(null)
  const [part, setPart] = useState<PartTrack | null>(null)
  const [partVersion, setPartVersion] = useState(0)  // bumped after an edit is saved
  const [audioPath, setAudioPath] = useState('')
  const [imports, setImports] = useState<Import[]>([])
  const [openImport, setOpenImport] = useState('')  // the key of the import shown instead of a song
  const [now, setNow] = useState(() => Date.now())  // for the imports' elapsed time
  const [target, setTarget] = useState<Target>({ kind: 'song' })
  const [history, setHistory] = useState<SessionRow[]>([])
  const [pending, setPending] = useState<Pending[]>([])
  const [selected, setSelected] = useState('')
  const [reports, setReports] = useState<Record<string, Report>>({})
  const [lessons, setLessons] = useState<Record<string, Lesson | 'writing' | string>>({})  // string: error
  const [drillTitles, setDrillTitles] = useState<Record<string, string>>({})
  const [difficulty, setDifficulty] = useState(2)
  const [playError, setPlayError] = useState('')
  const [dock, setDock] = useState<DockTab>('takes')
  const [dockOpen, setDockOpen] = useState(true)
  const [browserOpen, setBrowserOpen] = useState(true)
  const [dropping, setDropping] = useState(false)  // a file is dragged over the studio
  const [hides, setHides] = useState<Record<string, number>>({})  // per part: notes less sure than this are hidden
  const [edit, setEdit] = useState(false)  // correcting the part, not practising it
  const [find, setFind] = useState('')
  const [editing, setEditing] = useState<Editing | null>(null)  // the song or take being renamed or removed
  const fileInput = useRef<HTMLInputElement>(null)

  const song = openImport ? null : songs?.find((s) => s.song_id === songId) ?? null
  const shownImport = imports.find((i) => i.key === openImport) ?? null
  const parts = song?.tracks.filter((t) => t.role !== 'user_take' && !isDrill(t.track_id) && t.notes > 0) ?? []
  const prof = profile(instrument.kind)
  const playing = !!panel && panel.transport_state !== 'stopped'

  const drill = target.kind === 'drill' ? target.drill : null
  const hideKey = `f0craft.hide.${songId}.${trackId}`
  const hide = drill ? 0 : hides[hideKey] ?? Number(localStorage.getItem(hideKey) ?? 0)
  const setHide = (v: number) => { setHides((h) => ({ ...h, [hideKey]: v })); localStorage.setItem(hideKey, String(v)) }

  // --- library -------------------------------------------------------------------------------
  const load = (select?: string) =>
    api<Song[]>('/songs').then((list) => {
      setSongs(list)
      setApiError('')
      setAway(serverAway)
      if (select) setSongId(select)
    }, (e) => setApiError(e instanceof ApiError ? e.message : 'The library is not running. Start F0Craft with ./f0craft; this page then carries on.'))
  useEffect(() => { load() }, [])
  useEffect(() => {  // it was stopped or is still starting: look again until it is there
    if (!apiError && !away) return
    const t = window.setInterval(() => load(), 3000)
    return () => window.clearInterval(t)
  }, [apiError, away])

  const loadHistory = (id = songId) =>
    id ? api<SessionRow[]>(`/sessions?song_id=${id}`).then(setHistory, () => {}) : setHistory([])

  useEffect(() => {
    localStorage.setItem('f0craft.song', songId)
    if (!song) return
    const melody = parts.find((t) => t.instrument === 'vocals') ?? parts.find((t) => t.role === 'melody') ?? parts[0]
    setTrackId(melody?.track_id ?? '')
    setLoop({ from: 0, to: 0 })
    setClickBpm(song.bpm ? Math.round(song.bpm) : 0)
    setAudioPath('')
    setTarget({ kind: 'song' })
    setSelected('')
    loadHistory(song.song_id)
  }, [songId, !!songs])  // a new song, or the first list: not every reload (saving an edit reloads it)

  useEffect(() => {
    if (!songId) return setDoc(null)
    api<SongDoc>(`/songs/${songId}?contours=false`).then(setDoc, () => setDoc(null))
  }, [songId, partVersion])
  // The song's own sections, chords and beats: on an imported recording they sit on the analysis
  // track, not on the transcribed parts.
  const lanes = doc?.tracks.find((t) => t.role !== 'user_take' && (t.chords.length || t.sections.length || t.beats.length)) ?? null
  useEffect(() => {
    const t = doc?.tracks.find((x) => x.track_id === trackId) ?? null
    // A part without its own sections and chords is studied over the song's.
    setPart(t && lanes && !t.chords.length && !t.sections.length ? { ...t, chords: lanes.chords, sections: lanes.sections } : t)
  }, [doc, trackId])

  // --- each take: score it as soon as the engine hands it in ---------------------------------
  // The engine keeps a take until it hears take_saved, so one that can't be stored now is tried
  // again: here every few seconds while the library is away, or by the next tab that opens.
  const seenTakes = useRef(new Set<string>())
  const songNow = useRef(songId)
  songNow.current = songId
  useEffect(() => {
    for (const take of takes) {
      if (seenTakes.current.has(take.take_id)) continue
      seenTakes.current.add(take.take_id)
      keepTake(take)
    }
  }, [takes])
  const keepTake = (take: SessionTake) => {
    const tag = take.tag as JamTag | null
    const id = take.take_id
    const saved = (refused = false) => send('take_saved', { take_id: id, refused })
    const label = tag?.kind === 'drill' ? `Drill: ${tag.title}` : 'New take'
    if (!tag || take.passes === 0) return saved()  // stopped during the count-in, or a jam started elsewhere
    // Stopped, moved or put to another speed at once: that was not a take.
    const began = take.jam.start_sec ?? take.jam.loop_start_sec
    if (((tag.kind === 'song' && !take.jam.loop) || take.reason === 'speed' || began > take.jam.loop_start_sec)
      && take.jam.end_sec - began < 2 * take.jam.playback_rate) return saved()
    setDock('takes')
    dockAfter.current = true
    if (!keys.current.playing) setDockOpen(true)
    const kind = profile(take.instrument.kind).input
    const heard = kind === 'midi' ? take.takes.midi : take.takes.audio
    if (!heard) {
      saved()
      setPending((p) => [{ id, label, state: 'unheard',
        detail: kind === 'midi' ? 'No MIDI notes came in. Is the keyboard connected? To play through the microphone, choose Piano or keyboard (microphone) at the top.'
          : take.instrument.kind === 'chords' ? 'No chords were heard. Check the mic level.'
          : 'No notes were heard. Check the mic level and that the right instrument is chosen.' }, ...p])
      return
    }
    setPending((p) => [{ id, label, state: 'scoring', detail: 'Scoring…' }, ...p])
    const show = (state: 'scoring' | 'failed', detail: string) => setPending((p) => p.map((x) => x.id === id ? { ...x, state, detail } : x))
    const store = () => api<{ session_id: string; report: Report }>('/sessions', { method: 'POST', json: {
      take_id: id, song_id: tag.song_id, reference_track_id: tag.track_id,
      mode: tag.kind === 'drill' || take.instrument.kind === 'chords' ? 'jam_sync' : tag.mode ?? mode,
      instrument: take.instrument.kind === 'chords' ? 'chords' : kind === 'midi' ? 'midi' : 'audio', user_take: heard,
      loop_start_sec: take.jam.loop_start_sec, loop_end_sec: take.jam.loop_end_sec,
      min_confidence: tag.kind === 'song' ? tag.min_confidence ?? 0 : 0,
      start_sec: began, end_sec: take.jam.end_sec, playback_rate: take.jam.playback_rate,
      telemetry: { compensation_ms: take.compensation_ms, calibrated: take.calibrated, passes: take.passes,
                   reason: take.reason, instrument: take.instrument },
    } }).then((s) => {
      saved()
      setPending((p) => p.filter((x) => x.id !== id))
      setReports((r) => ({ ...r, [s.session_id]: s.report }))
      if (tag.song_id !== songNow.current) return
      setSelected(s.session_id)
      loadHistory(tag.song_id)
    }, (e) => {
      const status = e instanceof ApiError ? e.status : 0
      if (status >= 400 && status < 500) {  // it will never be accepted: the engine puts it aside
        saved(true)
        return show('failed', `Scoring failed: ${e.message}`)
      }
      show('scoring', status === 503 ? `${e.message} The take is kept and will be scored when the server can be used.`
        : status ? 'The library reported an error. The take is kept; trying again…'
        : 'The library is not running. The take is kept and will be scored when it is back.')
      window.setTimeout(store, 4000)
    })
    store()
  }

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

  const keepLesson = (sessionId: string, raw: Lesson) => {
    // Lessons from before P6 call the notation "tabs".
    const l = { ...raw, drills: raw.drills.map((d) => ({ ...d, notation: d.notation ?? (d as { tabs?: string }).tabs ?? '' })) }
    setLessons((x) => ({ ...x, [sessionId]: l }))
    setDrillTitles((t) => ({ ...t, ...Object.fromEntries(l.drills.map((d) => [d.track.track_id, d.title])) }))
  }
  const getLesson = (sessionId: string) => {
    setLessons((x) => ({ ...x, [sessionId]: 'writing' }))
    api<Lesson>('/tutor/lesson', { method: 'POST',
      json: { session_id: sessionId, instrument: instrument.kind, key: instrument.key, layout: instrument.layout ?? 'richter',
              difficulty_level: difficulty } })
      .then((l) => { keepLesson(sessionId, l); loadHistory() },
            (e) => setLessons((x) => ({ ...x, [sessionId]: `Drills failed: ${e.message}` })))
  }

  // --- transport -----------------------------------------------------------------------------
  const play = async (region = loop) => {
    if (!song) return
    prep.current?.abort()
    setPlayError('')
    // Guided resolution: the engine prefers the hole the part expects when a pitch has two.
    const expected = instrument.kind === 'harmonica' && partRef.current ? harpExpected(partRef.current.notes, instrument.key, instrument.layout) : []
    if (target.kind === 'drill') {
      const d = target.drill
      const end = Math.max(...d.track.notes.map((n) => n.start_sec + n.duration_sec))
      send('start_jam', { duration_sec: end + 60 / d.tempo_bpm, metronome_enabled: true, bpm: d.tempo_bpm, playback_rate: speed, expected,
                          tag: { kind: 'drill', song_id: song.song_id, track_id: d.track.track_id, title: d.title } })
      return
    }
    // The song's recording with the part beside it for the crossfader; with no recording, your
    // own backing track, else the part alone. The engine plays the part itself, at any speed.
    const ac = new AbortController()
    prep.current = ac
    const failed = (what: string, e: unknown) => ac.signal.aborted ? undefined : setPlayError(`${what}: ${(e as Error).message}`)
    let path = song.audio_path ?? audioPath.trim()
    const notes = surer(part?.notes ?? [], hide).map((n) => [+(n.pitch_midi + n.cents_offset / 100).toFixed(2), +n.start_sec.toFixed(3), +n.duration_sec.toFixed(3), n.velocity ?? 90])
    if (!path && !notes.length) return setPlayError('This part has no notes to play')
    const synth = song.audio_path ? { part: notes } : path ? undefined : { backing: notes }
    if (song.audio_path) {  // it may have to come from a server first
      setPreparing('Getting the recording…')
      try {
        path = (await api<{ audio_path: string }>('/recording', { method: 'POST', json: { audio_path: path }, signal: ac.signal })).audio_path
      } catch (e) {
        return failed('Could not get the recording', e)
      } finally {
        setPreparing('')
      }
    }
    if (ac.signal.aborted) return
    send('set_mix', song.audio_path ? mixOf(fade) : { recording: 1, part: 1 })
    send('start_jam', { audio_path: path, synth, loop_start_sec: region.from, loop_end_sec: region.to, loop: repeat && region.to > 0,
                        playback_rate: speed, metronome_enabled: click && clickBpm > 0, count_in: countIn && clickBpm > 0, bpm: clickBpm, expected,
                        tag: { kind: 'song', song_id: song.song_id, track_id: trackId, mode, min_confidence: hide } })
  }
  // Stop goes back to the start marker; with "stay where stopped" in Setup the marker moves there.
  const stop = (stay = localStorage.getItem('f0craft.stopInPlace') === '1') => {
    const j = latest.current?.jam
    prep.current?.abort()
    if (stay && j && j.elapsed_sec >= 0 && target.kind === 'song' && !loop.to)
      setLoop({ from: jamSongTime(j), to: 0 })
    send('stop_jam')
  }

  // Also while playing: the engine goes on at the new speed within a tenth of a second.
  const rateNow = playing ? panel?.jam?.playback_rate : undefined
  useEffect(() => {
    if (rateNow === undefined || Math.abs(rateNow - speed) < 1e-6) return
    const t = window.setTimeout(() => send('set_speed', { playback_rate: speed }), 40)  // a drag passes many values
    return () => clearTimeout(t)
  }, [speed])
  // An opened song is likely to be played: the engine reads its recording now.
  const audio = song?.audio_path
  useEffect(() => {
    if (connected && audio)
      api<{ audio_path: string }>('/recording', { method: 'POST', json: { audio_path: audio } }).then((r) => send('prepare', r), () => {})
  }, [audio, connected])

  const pause = () => stop(true)  // Play goes on from there
  // A bar back or forward, also while playing: what was played so far is a take of its own.
  const songBeats = lanes?.beats ?? []
  const jumped = useRef({ to: 0, at: 0 })
  const jump = (dir: -1 | 1) => {
    const j = latest.current?.jam
    const t = performance.now() - jumped.current.at < 700 ? jumped.current.to : playing && j ? jamSongTime(j) : loop.from  // pressed again before it got there
    const to = barFrom(t, dir, songBeats, song?.bpm ?? null)
    if (dir > 0 && to >= (doc?.metadata.duration_sec ?? 0) - 0.5) return
    jumped.current = { to, at: performance.now() }
    setLoop({ from: to, to: 0 })
    if (playing) play({ from: to, to: 0 })
  }
  // While playing, the roll gets the room of the lower panel.
  const dockAfter = useRef(false)
  useEffect(() => {
    if (playing) { dockAfter.current = dockOpen; setDockOpen(false) }
    else if (dockAfter.current) setDockOpen(true)
  }, [playing])

  const blocked = !connected ? 'The engine is not running. Start F0Craft with ./f0craft.' : !song ? 'Choose a song.'
    : target.kind === 'song' && !trackId ? 'This song has no part to play along with.' : preparing

  // Space plays and stops, as in every DAW, also after a click on a button; a button reached with
  // the Tab key is pressed by it, as everywhere. L loops.
  const pointed = useRef(false)  // the last thing used was the mouse
  const keys = useRef({ playing, blocked, play, stop })
  useEffect(() => { keys.current = { playing, blocked, play, stop } })
  useEffect(() => {
    if (hidden) return
    const onKey = (e: KeyboardEvent) => {
      const el = e.target as HTMLElement
      if (e.key === 'Tab') pointed.current = false
      const control = el.closest('button, select, summary, input[type=file], input[type=range]')
      if (control && e.code === 'Space') {
        if (!pointed.current && !control.matches('input[type=range]')) return  // a slider has no use for it
        (control as HTMLElement).blur()  // else letting go of the key presses it
      } else if (control?.matches('select')) return  // letters choose in it
      if (el.closest('input:not([type=file], [type=range]), textarea, dialog, [contenteditable]') || e.ctrlKey || e.metaKey || e.altKey) return
      if (e.code === 'Space') {
        e.preventDefault()
        const k = keys.current
        if (k.playing) k.stop()
        else if (!k.blocked) k.play()
      } else if (e.key.toLowerCase() === 'l' && !keys.current.playing) setRepeat((r) => !r)
      else if (e.key.toLowerCase() === 'e') setEdit((x) => !x)
    }
    const onPointer = () => { pointed.current = true }
    window.addEventListener('keydown', onKey)
    window.addEventListener('pointerdown', onPointer, true)
    return () => { window.removeEventListener('keydown', onKey); window.removeEventListener('pointerdown', onPointer, true) }
  }, [hidden])

  // --- imports: each opens as its own document, with the analysis' progress, until it's a song --
  const editImport = (key: string, change: Partial<Import>) =>
    setImports((list) => list.map((i) => (i.key === key ? { ...i, ...change } : i)))
  const openSong = (id: string) => { setOpenImport(''); setSongId(id) }

  useEffect(() => {  // imports still running in the API, e.g. after a reload
    api<Job[]>('/jobs').then((jobs) => setImports((list) => [...list, ...jobs.filter((j) => !list.some((i) => i.key === j.job_id))
      .map((j) => ({ key: j.job_id, filename: j.filename, job: j, error: '', started: Date.parse(j.created_at) }))]), () => {})
  }, [])

  const running = imports.filter((i) => i.job && (i.job.state === 'queued' || i.job.state === 'running'))
  useEffect(() => {
    if (!running.length) return
    const t = setInterval(async () => {
      setNow(Date.now())
      for (const i of running) {
        const job = await api<Job>(`/jobs/${i.job!.job_id}`).catch(() => null)
        if (!job) continue
        if (job.state === 'cancelled') {
          setImports((list) => list.filter((x) => x.key !== i.key))
          setOpenImport((open) => (open === i.key ? '' : open))
          toast(`Import of ${i.filename} cancelled`)
        } else if (job.state === 'done') {
          setImports((list) => list.filter((x) => x.key !== i.key))
          toast(`${i.filename} is ready to study`)
          await load()
          setOpenImport((open) => {
            if (open === i.key) setSongId(job.song_id!)
            return open === i.key ? '' : open
          })
        } else editImport(i.key, { job, error: job.state === 'failed' ? job.error ?? 'The analysis failed.' : '' })
      }
    }, 1000)
    return () => clearInterval(t)
  }, [running.map((i) => i.key).join()])

  const upload = async (file: File, asSong = false) => {
    const form = new FormData()
    form.append('file', file)
    const attach = !asSong && song && /\.(mid|midi)$/i.test(file.name)  // a MIDI file adds parts to the open song
    if (attach) form.append('song_id', song.song_id)
    const key = `upload-${Date.now()}`
    if (!attach) {
      setImports((list) => [...list, { key, filename: file.name, job: null, error: '', started: Date.now() }])
      setOpenImport(key)
      setNow(Date.now())
    }
    try {
      const r = await api<{ song_id?: string; job_id?: string }>('/songs/import', { method: 'POST', body: form })
      if (r.job_id) return editImport(key, { job: { job_id: r.job_id, filename: file.name, state: 'queued', song_id: null,
                                                  error: null, stage: null, progress: 0, created_at: new Date().toISOString() } })
      setImports((list) => list.filter((x) => x.key !== key))
      await load()
      openSong(r.song_id!)
      if (attach) toast(`Added the parts from ${file.name}`)
    } catch (e) {
      if (attach) setPlayError(`Could not add ${file.name}: ${(e as Error).message}`)
      else editImport(key, { error: (e as Error).message })
    }
  }

  const demo = async () => {
    const r = await fetch(`${import.meta.env.BASE_URL}demo.mid`)
    upload(new File([await r.blob()], 'Demo - First steps.mid', { type: 'audio/midi' }), true)
  }
  const editSong = (s: Song) => setEditing({ what: 'song', id: s.song_id, name: s.title, loses: 'The song, its recording, and its takes and drills are removed.' })
  const editTake = (h: SessionRow) => setEditing({ what: 'take', id: h.session_id, name: h.title ?? '', placeholder: plainLabel(h),
                                                   loses: 'The take, its score and the drills written from it are removed.' })
  const exported = (what: string) => toast(`${what} exported as MIDI to your downloads`)
  const exportUrl = (tracks?: string, from?: number, to?: number, id = song?.song_id) => {
    const q = new URLSearchParams({ ...(tracks && { tracks }), ...(to && { from_sec: `${from}`, to_sec: `${to}` }) })
    return `${API_URL}/songs/${id}/export.mid${q.size ? `?${q}` : ''}`
  }
  const download = (url: string, what: string) => { const a = document.createElement('a'); a.href = url; a.download = ''; a.click(); exported(what) }

  // Take labels: song takes numbered in the order they were played; drill takes by drill title.
  const numbered = useMemo(() => {
    const songTakes = history.filter((h) => !isDrill(h.reference_track_id)).reverse()
    return new Map(songTakes.map((h, i) => [h.session_id, i + 1]))
  }, [history])
  const labelOf = (h: SessionRow) => h.title ?? plainLabel(h)
  const howOf = (h: SessionRow) => [timeOf(h.created_at), PROFILES.find((p) => p.kind === h.instrument)?.label.split(' (')[0],
    h.playback_rate !== 1 && `${Math.round(h.playback_rate * 100)}% speed`].filter(Boolean).join(', ')
  const plainLabel = (h: SessionRow) => isDrill(h.reference_track_id)
    ? `Drill: ${drillTitles[h.reference_track_id] ?? 'practice'}` : `Take ${numbered.get(h.session_id)}`

  const rename = (name: string) => editing!.what === 'song'
    ? api(`/songs/${editing!.id}`, { method: 'PATCH', json: { title: name } }).then(() => load())
    : api(`/sessions/${editing!.id}`, { method: 'PATCH', json: { title: name } }).then(() => loadHistory())
  const remove = async () => {
    const { what, id } = editing!
    await api(what === 'song' ? `/songs/${id}` : `/sessions/${id}`, { method: 'DELETE' })
    setTarget({ kind: 'song' })  // the drill that was open may be gone too
    if (what === 'song') { if (id === songId) { setSongId(''); setHistory([]); setSelected('') } await load() }
    else { if (id === selected) setSelected(''); await loadHistory() }
  }

  const forThisInstrument = (l: Lesson | string | undefined) => typeof l === 'object' && l.instrument?.kind === instrument.kind
    && (instrument.kind !== 'harmonica' || l.instrument?.key === instrument.key)
  const report = reports[selected]
  const lesson = lessons[selected]
  const shown: PartTrack | null = drill
    ? { track_id: drill.track.track_id, role: 'drill', instrument: instrument.kind, provenance: 'algorithmic', algorithm: 'tutor',
        chords: [], sections: [],
        notes: drill.track.notes.map((n) => ({ ...n, cents_offset: 0, confidence: 1, source: 'f0craft_tutor' })) }
    : part
  const heard = useMemo(() => shown && { ...shown, notes: surer(shown.notes, hide) }, [shown, hide])  // what is played and judged
  useEffect(() => { partRef.current = heard })
  const marks = report && row && shown && row.reference_track_id === shown.track_id ? marksOf(report) : null
  const message = playError || (result && !result.ok && result.action !== 'set_instrument' ? `${result.action.replace('_', ' ')}: ${result.detail}` : '')

  useCommands('studio', () => hidden ? [] : [
    { label: playing ? 'Stop' : 'Play', keys: 'Space', run: () => (playing ? stop() : play()), off: !playing && !!blocked },
    { label: edit ? 'Practise this part' : 'Edit this part', keys: 'E', run: () => setEdit(!edit), off: !song || !!drill },
    { label: 'Pause', run: pause, off: !playing || !!drill || !!loop.to },
    { label: 'Back a bar', run: () => jump(-1), off: !song || !!drill || !!loop.to },
    { label: 'Forward a bar', run: () => jump(1), off: !song || !!drill || !!loop.to },
    { label: repeat ? 'Loop off' : 'Loop on', keys: 'L', run: () => setRepeat(!repeat), off: playing || !loop.to || !!drill },
    { label: click ? 'Click off' : 'Click on', run: () => setClick(!click), off: playing || !clickBpm || !!drill },
    { label: countIn ? 'Count-in off' : 'Count-in on', run: () => setCountIn(!countIn), off: playing || !clickBpm || !!drill },
    { label: 'Clear the loop', run: () => setLoop({ from: 0, to: 0 }), off: playing || (!loop.from && !loop.to) },
    { label: 'Import a song…', run: () => fileInput.current?.click(), off: playing },
    { label: 'Add the demo song', run: demo, off: playing },
    { label: 'Export all parts as MIDI', run: () => download(exportUrl(), 'All parts'), off: !song || !parts.length },
    { label: 'Export the loop as MIDI, all parts', run: () => download(exportUrl(undefined, loop.from, loop.to), 'The loop'), off: !song || !parts.length || !loop.to },
    { label: 'Export this part as MIDI', run: () => download(exportUrl(trackId), 'This part'), off: !song || !trackId },
    { label: browserOpen ? 'Hide the song list' : 'Show the song list', run: () => setBrowserOpen(!browserOpen) },
    { label: dockOpen ? 'Hide takes, coach and progress' : 'Show takes, coach and progress', run: () => setDockOpen(!dockOpen) },
    ...(songs ?? []).filter((x) => x.song_id !== song?.song_id).map((x) => ({ label: `Open ${x.title}`, run: () => openSong(x.song_id), off: playing })),
    ...parts.filter((t) => t.track_id !== trackId).map((t) => ({ label: `Show part: ${partName(t)}`, run: () => setTrackId(t.track_id), off: playing })),
  ])

  return (
    <section className={`studio${dockOpen ? '' : ' dock-closed'}`} hidden={hidden} aria-label="Studio"
      onDragOver={(e) => { if (!playing && e.dataTransfer.types.includes('Files')) { e.preventDefault(); setDropping(true) } }}
      onDragLeave={(e) => { if (!e.currentTarget.contains(e.relatedTarget as Node)) setDropping(false) }}
      onDrop={(e) => { e.preventDefault(); setDropping(false); if (!playing) [...e.dataTransfer.files].forEach((f) => upload(f)) }}>
      {dropping && <div className="drop-here" aria-hidden="true">
        <p>Drop to import{song ? '. A MIDI file adds its parts to the open song.' : ''}</p></div>}
      {editing && <EditDialog key={editing.id} item={editing} rename={rename} remove={remove} close={() => setEditing(null)} />}
      <Transport playing={playing} blocked={blocked} play={() => play()} stop={() => stop()} pause={pause} jump={song && !drill ? jump : null} latest={latest} readout={readout}
        fade={song?.audio_path && !drill ? fade : null}
        setFade={(f) => { setFade(f); localStorage.setItem('f0craft.fade', String(f)); if (playing) send('set_mix', mixOf(f)) }}
        speed={speed} setSpeed={setSpeed} countIn={countIn}
        setCountIn={(c) => { setCountIn(c); localStorage.setItem('f0craft.countIn', c ? '1' : '0') }} repeat={repeat} setRepeat={setRepeat} click={click} setClick={setClick}
        clickBpm={clickBpm} setClickBpm={setClickBpm} loop={drill ? { from: 0, to: 0 } : loop} setLoop={setLoop} mode={mode} setMode={setMode}
        drill={drill} beats={drill ? [] : songBeats}
        bpm={drill ? drill.tempo_bpm : song?.bpm ?? null}
        chords={instrument.kind === 'chords'} expected={heard?.notes ?? []} instrumentInput={prof.input} />
      {(message || preparing) && <p className={message ? 'banner error' : 'banner'} role="status">{message || preparing}
        {!message && preparing && <button className="tool" onClick={() => { prep.current?.abort(); setPreparing('') }}>Cancel</button>}</p>}
      {instrument.kind === 'chords' && shown && !message && !preparing && (drill || !shown.chords.length) && <p className="banner">
        {drill ? 'This drill is single notes: choose a single-note instrument to play it.'
          : 'This song has no chords to score you against. Press Edit, then double-click the Chords lane to add them.'}</p>}
      {drill && <DrillSheet drill={drill} latest={latest} />}

      <div className={`studio-main${browserOpen ? '' : ' browser-closed'}`}>
        <aside className="browser" aria-label="Songs">
          <div className="pane-head">
            <h2>Songs</h2>
            <label className={`tool import${playing ? ' disabled' : ''}`}
              title="Import a recording, a MIDI file, a MusicXML score or an .f0c file. Or drop files anywhere in the Studio.">
              <span aria-hidden="true">+</span>{browserOpen && ' Import a song'}
              <input ref={fileInput} type="file" accept="audio/*,.mid,.midi,.musicxml,.mxl,.xml,.f0c,.json" disabled={playing} aria-label="Import a song"
                onChange={(e) => { const f = e.target.files?.[0]; e.target.value = ''; if (f) upload(f) }} /></label>
            <button className="tool" onClick={() => setBrowserOpen(!browserOpen)} aria-expanded={browserOpen}
              title={browserOpen ? 'Hide the song list' : 'Show the song list'}>{browserOpen ? '‹' : '›'}</button>
          </div>
          {browserOpen && <>
            {away && !apiError && <p className="error pad" role="status">{away} You can play the songs opened before; takes are kept and scored later.</p>}
            {apiError ? <p className="error pad">{apiError}</p> : (
              <ul className="songs">
                {(songs?.length ?? 0) > 7 && <li><input className="find" type="search" value={find} placeholder="Find a song" aria-label="Find a song"
                  onChange={(e) => setFind(e.target.value)} /></li>}
                {imports.map((i) => (
                  <li key={i.key}>
                    <button className={`song importing${i.key === openImport ? ' on' : ''}`} aria-current={i.key === openImport}
                      disabled={playing} onClick={() => setOpenImport(i.key)}>
                      <span className="song-title">{i.filename}</span>
                      <span className={i.error ? 'error' : 'muted'}>{importStatus(i)}</span>
                      {!i.error && <span className="mini-bar"><span style={{ width: `${importProgress(i) * 100}%` }} /></span>}
                    </button>
                  </li>
                ))}
                {songs?.filter((s) => `${s.title} ${s.artist ?? ''}`.toLowerCase().includes(find.trim().toLowerCase())).map((s) => (
                  <li key={s.song_id} className="with-more">
                    <button onContextMenu={(e) => openMenu(e, [
                      { label: 'Open', run: () => openSong(s.song_id), off: playing || song?.song_id === s.song_id },
                      { label: 'Rename or remove…', run: () => editSong(s), off: playing }, null,
                      { label: 'Export all parts as MIDI', run: () => download(exportUrl(undefined, 0, 0, s.song_id), s.title) }])}
                      className={`song${song?.song_id === s.song_id ? ' on' : ''}`} aria-current={song?.song_id === s.song_id}
                      disabled={playing} onClick={() => openSong(s.song_id)}>
                      <span className="song-title">{s.title}</span>
                      <span className="muted">{[s.musical_key, s.bpm ? `${Math.round(s.bpm)} BPM` : null,
                        s.audio_path ? 'recording' : s.source_type === 'musicxml' ? 'score' : 'MIDI'].filter(Boolean).join(', ')}</span>
                    </button>
                    <button className="more" disabled={playing} aria-label={`Rename or remove ${s.title}`} title="Rename or remove"
                      onClick={() => editSong(s)}>⋯</button>
                  </li>
                ))}
                {songs && !songs.length && !imports.length && <li className="pad empty-songs">
                  <p className="muted">No songs yet. Drop a recording, a MIDI file or a MusicXML score anywhere here, or start with a short tune.</p>
                  <button className="primary small" onClick={demo}>Add the demo song</button></li>}
              </ul>
            )}
            {song && doc && <SongFacts doc={doc} lanes={lanes} />}
            {song && parts.length > 0 && (
              <div className="export pad" title="A MIDI file of the notes, tempo, meter, sections and chord symbols, for a DAW or notation program">
                <span className="muted">Export as MIDI</span>
                <a className="tool" href={exportUrl()} download onClick={() => exported('All parts')}>All parts</a>
                {trackId && <a className="tool" href={exportUrl(trackId)} download onClick={() => exported('This part')}>This part</a>}
              </div>
            )}
            {song && !song.audio_path && !drill && (
              <label className="pad">No recording: Play plays the part with a simple synth. A backing track to use instead (optional)
                <input value={audioPath} placeholder="/home/you/music/song.flac" disabled={playing}
                  onChange={(e) => setAudioPath(e.target.value)} /></label>
            )}
          </>}
        </aside>

        <div className="center">
          {shownImport ? (
            <ImportDoc imp={shownImport} now={now} onCancel={() => {
              editImport(shownImport.key, { cancelling: true })
              api(`/jobs/${shownImport.job!.job_id}/cancel`, { method: 'POST' })
                .catch((e) => { editImport(shownImport.key, { cancelling: false }); toast(`Could not cancel: ${e.message}`) })
            }} onClose={() => {
              setImports((list) => list.filter((x) => x.key !== shownImport.key))
              setOpenImport('')
            }} />
          ) : song && shown ? (
            <Arrangement playFrom={(t) => { const r = { from: t, to: 0 }; setLoop(r); play(r) }} exportMidi={(a, b) => download(exportUrl(trackId, a, b), 'The stretch')}
              key={`${song.song_id}/${shown.track_id}`} songId={song.song_id} part={shown} readOnly={!!drill} editing={edit} setEditing={setEdit} hide={hide} setHide={setHide} playing={playing} partLabel={drill ? drill.title : partName(shown)}
              bpm={drill ? drill.tempo_bpm : song.bpm} beats={drill ? [] : lanes?.beats ?? []}
              duration={drill ? 0 : doc?.metadata.duration_sec ?? 0} instrument={instrument} hasAudio={!drill && !!song.audio_path}
              loop={drill ? { from: 0, to: 0 } : loop} setLoop={drill ? () => {} : setLoop} latest={latest}
              playheadKind={drill ? 'drill' : 'song'} marks={marks}
              onSaved={() => { setPartVersion((v) => v + 1); load(song.song_id) }}
              toolbar={drill
                ? <button className="tool" onClick={() => setTarget({ kind: 'song' })} disabled={playing}>‹ Back to the song</button>
                : <label className="inline">Part{shown && <span className="part-swatch" aria-hidden
                    style={{ background: partColor(partSwatch(shown.instrument, shown.track_id)) }} />}<select value={trackId} onChange={(e) => setTrackId(e.target.value)} disabled={playing || !parts.length}>
                    {parts.map((t) => <option key={t.track_id} value={t.track_id}>
                      {partName(t)} ({t.notes} notes{t.provenance === 'human_verified' ? ', checked' : ''})</option>)}
                  </select></label>} />
          ) : (
            <div className="empty">
              {song ? <p>This song has no part with notes to study.</p> : <>
                <h2>Choose a song to study and play along with</h2>
                <p className="muted">Import a recording and it is separated into parts, transcribed, and given chords,
                  sections and a tempo. MIDI and .f0c files are read as they are. Drop files anywhere here.</p>
                {songs && !songs.length && <p><button className="primary" onClick={demo}>Add the demo song</button>
                  <span className="muted"> An eight-bar tune with a melody and a bass line.</span></p>}
                <p className="muted">Press <kbd>Ctrl</kbd> <kbd>K</kbd> for every command.</p>
              </>}
            </div>
          )}
        </div>
      </div>

      <section className="dock" aria-label="Takes, coach and progress" hidden={!!shownImport}>
        <div className="tabs" role="tablist">
          {([['takes', `Takes${history.length ? ` (${history.length})` : ''}`], ['coach', 'Coach'], ['progress', 'Progress']] as const).map(([k, name]) => (
            <button key={k} role="tab" aria-selected={dock === k} className={`tab${dock === k ? ' on' : ''}`}
              onClick={() => { setDock(k); setDockOpen(true) }}>{name}</button>
          ))}
          <span className="spacer" />
          <button className="tool" onClick={() => setDockOpen(!dockOpen)} aria-expanded={dockOpen}>{dockOpen ? 'Hide' : 'Show'}</button>
        </div>
        <div className={`dock-body on-${dock}`} hidden={!dockOpen}>
          <div className="results" hidden={dock !== 'takes'}>
            <ol className="takes" aria-label="Takes">
              {pending.map((p) => (
                <li key={p.id} className={`take ${p.state}`}>
                  <span className="take-name">{p.label}</span>
                  <span className={p.state === 'scoring' ? 'muted' : 'error'}>{p.detail}</span>
                </li>
              ))}
              {history.map((h) => (
                <li key={h.session_id} className="with-more">
                  <button onContextMenu={(e) => openMenu(e, [
                    { label: 'Show how it went', run: () => setSelected(h.session_id) },
                    { label: 'Rename or remove…', run: () => editTake(h), off: playing }])}
                    className={`take${h.session_id === selected ? ' selected' : ''}`} onClick={() => setSelected(h.session_id)}
                    aria-pressed={h.session_id === selected}>
                    <span className="take-name">{labelOf(h)}</span>
                    <span className="muted">{howOf(h)}</span>
                    <span className="take-score">{Math.round(h.composite_score)}</span>
                  </button>
                  <button className="more" disabled={playing} aria-label={`Rename or remove ${labelOf(h)}`} title="Rename or remove"
                    onClick={() => editTake(h)}>⋯</button>
                </li>
              ))}
              {!pending.length && !history.length && <li className="muted">Your takes appear here. Press Play or Space, play
                along, and each take is scored when the song ends or you stop.</li>}
            </ol>
            <div className="take-detail">
              {row && report ? <>
                <h3>{labelOf(row)} <span className="muted">{howOf(row)}</span></h3>
                <ReportView r={report} audio={report.instrument !== 'midi'} />
              </> : selected ? <p className="muted">Loading…</p> : <p className="muted">Choose a take to see how it went.</p>}
            </div>
          </div>

          <div className="coach" hidden={dock !== 'coach'}>
            {!row ? <p className="muted">Choose a take of the song, and the coach writes drills for the notes you missed,
              checked against your {prof.label.toLowerCase()} before you see them.</p>
              : report?.instrument === 'chords' || instrument.kind === 'chords' ? <p className="muted">The coach writes single-note drills. Choose a take played with a single-note instrument.</p>
              : isDrill(row.reference_track_id) ? <p className="muted">This is a drill take. Choose a take of the song for new drills.</p>
              : <>
                <h3>Drills for {labelOf(row)}</h3>
                {lesson !== 'writing' && !forThisInstrument(lesson) && (
                  <div className="row">
                    <span className="inline">Difficulty<Value label="Difficulty" value={difficulty} min={1} max={5} step={1} reset={2}
                      onChange={setDifficulty} format={(d) => `${d} of 5`} parse={parseFloat} /></span>
                    <button className="primary small" onClick={() => getLesson(row.session_id)}>Write {prof.label.toLowerCase()} drills</button>
                    {typeof lesson === 'string' && <p className="error">{lesson}</p>}
                  </div>
                )}
                {lesson === 'writing' && <p className="muted" aria-live="polite">Writing drills. The local model takes about a minute.</p>}
                {lesson && typeof lesson === 'object' && (
                  <LessonView l={lesson} practising={drill?.track.track_id ?? ''} busy={playing}
                    onPractise={(d) => setTarget({ kind: 'drill', drill: d })} />
                )}
              </>}
          </div>

          <div hidden={dock !== 'progress'}>
            {song ? <ProgressView songId={song.song_id} refresh={history.length} onLevel={setDifficulty} />
              : <p className="muted">Choose a song to see its history.</p>}
          </div>
        </div>
      </section>
    </section>
  )
}

// What the analysis found for the song, each with how sure it was: estimates, not facts.
function SongFacts({ doc, lanes }: { doc: SongDoc; lanes: { chords: unknown[]; sections: unknown[] } | null }) {
  const g = doc.global_analysis
  const alt = g.tempo?.alternatives.map((a) => Math.round(a.bpm)).filter((b) => b !== Math.round(g.tempo!.bpm))
  const found = doc.metadata.source_type === 'audio_file'
  return (
    <dl className="facts pad" aria-label={found ? 'What the analysis found' : 'From the file'}>
      <div><dt>Length</dt><dd>{clock(doc.metadata.duration_sec)}</dd></div>
      {g.key && <div><dt>Key</dt><dd>{g.key.root} {g.key.mode}{found && <span className="muted"> {pct(g.key.confidence)} sure</span>}</dd></div>}
      {g.tempo && <div><dt>Tempo</dt><dd>{Math.round(g.tempo.bpm)} BPM{found && <span className="muted"> {pct(g.tempo.confidence)} sure{alt?.length ? `, or ${alt.join(' or ')}` : ''}</span>}</dd></div>}
      {g.time_signature && <div><dt>Meter</dt><dd>{g.time_signature.numerator}/{g.time_signature.denominator}{found && <span className="muted"> {pct(g.time_signature.confidence)} sure</span>}</dd></div>}
      {lanes && <div><dt>Found</dt><dd>{lanes.chords.length} chords, {lanes.sections.length} sections</dd></div>}
    </dl>
  )
}

// The bar across the top: Play/Stop, loop, click, count-in and tempo; the position; speed and the
// crossfader; what you're playing, how close to the beat, and the input level.
function Transport({ playing, blocked, play, stop, pause, jump, latest, readout, fade, setFade, speed, setSpeed, countIn, setCountIn, repeat, setRepeat,
                     click, setClick, clickBpm, setClickBpm, loop, setLoop, mode, setMode, drill, beats, bpm, expected, chords, instrumentInput }: {
  playing: boolean; blocked: string; play: () => void; stop: () => void; pause: () => void; latest: RefObject<Telemetry | null>; readout: Readout
  jump: ((dir: -1 | 1) => void) | null  // a bar back or forward; null: nothing to move through
  fade: number | null; setFade: (f: number) => void  // null: there's only the one thing to hear
  speed: number; setSpeed: (s: number) => void; countIn: boolean; setCountIn: (c: boolean) => void
  repeat: boolean; setRepeat: (r: boolean) => void
  click: boolean; setClick: (c: boolean) => void; clickBpm: number; setClickBpm: (b: number) => void
  loop: Loop; setLoop: (l: Loop) => void; mode: 'jam_sync' | 'dtw_practice'; setMode: (m: 'jam_sync' | 'dtw_practice') => void
  drill: Drill | null; beats: Beat[]; bpm: number | null
  expected: { pitch_midi: number; start_sec: number }[]; instrumentInput: 'midi' | 'audio'
  chords: boolean  // a chord take: scored with the track only
}) {
  const counter = useRef<HTMLSpanElement>(null)
  const time = useRef<HTMLSpanElement>(null)
  const state = useRef<HTMLSpanElement>(null)
  const timing = useRef<HTMLSpanElement>(null)
  const meter = useRef<HTMLSpanElement>(null)
  const clip = useRef<HTMLButtonElement>(null)
  const taps = useRef<number[]>([])
  const noMove = 'A loop plays from its start: clear the loop first'
  const [bars, setBars] = useState(() => localStorage.getItem('f0craft.position') !== 'time')  // the big readout: bar.beat or time
  const [typingAt, setTypingAt] = useState(false)

  // Bar and beat of a song time, and back: from the detected beats, else the tempo in 4/4.
  const grid = useMemo(() => {
    const barOf: number[] = []
    let bar = 0
    for (const b of beats) { if (b.is_downbeat || !bar) bar++; barOf.push(bar) }
    const label = (t: number) => {
      if (beats.length) {
        let i = beats.findIndex((b) => b.time_sec > t + 1e-3) - 1
        if (i === -2) i = beats.length - 1
        if (i < 0) return '1.1'
        return `${barOf[i]}.${beats[i].beat_number}`
      }
      if (!bpm) return clock(t)
      const n = Math.floor(t / (60 / bpm) + 1e-6)
      return `${Math.floor(n / 4) + 1}.${(n % 4) + 1}`
    }
    const at = (b: number, beat: number) => {
      if (beats.length) return beats.find((x, i) => barOf[i] === b && x.beat_number >= beat)?.time_sec ?? NaN
      return bpm ? ((b - 1) * 4 + beat - 1) * (60 / bpm) : NaN
    }
    return { label, at, hasBars: beats.length > 0 || !!bpm }
  }, [beats, bpm])
  const showBars = bars && grid.hasBars

  // A typed start position: 1:23 or 83 is time, 12 or 12.3 is bar and beat when the readout shows bars.
  const startAt = (text: string) => {
    setTypingAt(false)
    const s = text.trim()
    const m = s.match(/^(\d+):(\d+(?:\.\d+)?)$/)
    const t = m ? +m[1] * 60 + +m[2] : showBars && /^\d+(\.\d+)?$/.test(s) ? grid.at(+s.split('.')[0], +(s.split('.')[1] ?? 1)) : parseFloat(s)
    if (Number.isFinite(t) && t >= 0) setLoop({ from: t, to: loop.to > t ? loop.to : 0 })
  }

  // The counter, state and input level move every frame from the latest telemetry, outside React.
  useEffect(() => {
    let raf = 0
    const frame = () => {
      raf = requestAnimationFrame(frame)
      const t = latest.current
      const j = t?.jam
      const at = j ? jamSongTime(j) : loop.from
      if (counter.current) counter.current.textContent = showBars ? grid.label(at) : clock(at)
      if (time.current) time.current.textContent = j ? `${showBars ? clock(at) : grid.label(at)} of ${clock(j.region_end_sec)}`
        : loop.to ? `loop ${clock(loop.from)} to ${clock(loop.to)}` : showBars ? clock(loop.from) : grid.label(loop.from)
      if (state.current) {
        const beat = j?.bpm ? 60 / j.bpm : 0
        const rec = !!j && j.elapsed_sec >= 0 && !j.finished
        state.current.textContent = !j ? '' : j.elapsed_sec < 0 ? (beat ? `Count-in ${Math.ceil(-j.elapsed_sec / beat)}` : 'Starting')
          : j.finished ? 'Finishing' : `Recording take${j.loop ? `, pass ${j.pass}` : ''}`
        state.current.className = `t-state${rec ? ' rec' : ''}`
      }
      const a = t?.audio_input
      if (meter.current) meter.current.style.width = `${Math.max(0, Math.min(100, (((a?.rms_db ?? -90) + 60) / 60) * 100))}%`
      if (clip.current && (a?.peak_db ?? -90) > -0.5) {  // latches until clicked
        clip.current.classList.add('on')
        clip.current.title = 'The input clipped: turn the mic gain down. Click to clear.'
      }
    }
    raf = requestAnimationFrame(frame)
    return () => cancelAnimationFrame(raf)
  }, [latest, grid, loop, showBars])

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
        if (timing.current && timing.current.textContent) { timing.current.textContent = ''; timing.current.className = 'timing' }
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

  // Tap tempo: the average gap of the last taps, a fresh start after a 2 s pause.
  const tap = () => {
    const now = performance.now()
    const last = taps.current.at(-1)
    taps.current = [...(last && now - last < 2000 ? taps.current : []), now].slice(-6)
    if (taps.current.length > 1) {
      const gaps = taps.current.slice(1).map((x, i) => x - taps.current[i])
      setClickBpm(Math.min(300, Math.max(20, Math.round(60000 / (gaps.reduce((a, b) => a + b) / gaps.length)))))
    }
  }

  return (
    <div className={`transport${playing ? ' running' : ''}`} role="region" aria-label="Transport">
      <div className="t-buttons">
        {playing
          ? <button className="play stop" onClick={stop} aria-label="Stop" title="Stop (Space)"><span className="icon-stop" /></button>
          : <button className="play" onClick={play} disabled={!!blocked} aria-label={drill ? 'Play the drill' : 'Play'}
              title={blocked || 'Play (Space)'}><span className="icon-play" /></button>}
        {jump && <div className="seg" role="group" aria-label="Move through the song">
          <button className="tool" disabled={!!loop.to} onClick={() => jump(-1)} aria-label="Back a bar" title={loop.to ? noMove : 'Back a bar'}><span className="icon-bar back" /></button>
          <button className="tool" disabled={!playing || !!loop.to} onClick={pause} aria-label="Pause"
            title={loop.to ? noMove : !playing ? 'Nothing is playing' : 'Stop here. Play goes on from this place; what you played is kept as a take.'}><span className="icon-pause" /></button>
          <button className="tool" disabled={!!loop.to} onClick={() => jump(1)} aria-label="Forward a bar" title={loop.to ? noMove : 'Forward a bar'}><span className="icon-bar" /></button>
        </div>}
        {!drill && <button className={`tool${repeat ? ' on' : ''}`} aria-pressed={repeat} disabled={playing || !loop.to}
          onClick={() => setRepeat(!repeat)} title={loop.to ? 'Repeat the loop until you stop (L)' : 'Drag on the ruler to choose a stretch to loop'}>Loop</button>}
        {!drill && <button className={`tool${click ? ' on' : ''}`} aria-pressed={click} disabled={playing || !clickBpm}
          onClick={() => setClick(!click)} title="Click on every beat while the song plays">Click</button>}
        {!drill && <button className={`tool${countIn ? ' on' : ''}`} aria-pressed={countIn} disabled={playing || !clickBpm}
          onClick={() => setCountIn(!countIn)} title="One bar of clicks before the song starts">Count-in</button>}
        {!drill && (click || countIn || !clickBpm) && <span className="tempo">
          {clickBpm > 0 ? <span className="muted">at</span> : <span className="muted">Tempo not known:</span>}
          {clickBpm > 0 && <Value label="Speed of the clicks" value={clickBpm} min={20} max={300} step={1} reset={bpm ? Math.round(bpm) : 120} disabled={playing}
            onChange={setClickBpm} format={(b) => `${b} BPM`} parse={parseFloat} />}
          <button className="tool" disabled={playing} onClick={tap} title="Tap the beat a few times to set the speed of the clicks. The song keeps its own: see Speed.">Tap</button>
        </span>}
      </div>

      <div className="lcd" aria-live="off">
        {typingAt
          ? <input className="counter typing" autoFocus defaultValue={showBars ? grid.label(loop.from) : clock(loop.from)} aria-label="Start position"
              onFocus={(e) => e.currentTarget.select()} onBlur={(e) => startAt(e.currentTarget.value)}
              onKeyDown={(e) => { if (e.key === 'Enter') startAt(e.currentTarget.value); else if (e.key === 'Escape') setTypingAt(false) }} />
          : <span ref={counter} className="counter" role="button" tabIndex={0} aria-label={showBars ? 'Bar and beat' : 'Time'}
              title={`Click to show ${showBars ? 'time' : 'bar and beat'}. Double-click to type where Play starts.`}
              onClick={() => { const b = !bars; setBars(b); localStorage.setItem('f0craft.position', b ? 'bars' : 'time') }}
              onDoubleClick={() => { if (!playing && !drill) setTypingAt(true) }} />}
        <span className="lcd-sub"><span ref={time} /> <span ref={state} className="t-state" /></span>
      </div>

      <div className="t-options">
        <span className="inline speed" role="group" aria-label="Speed of the song">Speed
          <button className="tool" disabled={speed <= 0.5} onClick={() => setSpeed(+Math.max(0.5, speed - 0.05).toFixed(2))} aria-label="Slower" title="Slower">−</button>
          <Value label="Speed" value={speed} min={0.5} max={1.25} step={0.05} reset={1}
            onChange={setSpeed} format={(v) => `${Math.round(v * 100)}%`} parse={(s) => parseFloat(s) / 100} />
          <button className="tool" disabled={speed >= 1.25} onClick={() => setSpeed(+Math.min(1.25, speed + 0.05).toFixed(2))} aria-label="Faster" title="Faster">+</button>
          {bpm && <span title="The song's tempo at this speed">{Math.round(bpm * speed)} BPM</span>}
        </span>
        {fade !== null && <span className="xfade">
          <span>Recording</span>
          <Value label="Crossfader, recording to part" value={fade} min={0} max={1} step={0.01} reset={0.5} onChange={setFade} fill
            format={(f) => `${Math.round((1 - f) * 100)} / ${Math.round(f * 100)}`}
            parse={(s) => parseFloat(s.split('/').at(-1)!) / 100} />
          <span>Part</span>
        </span>}
        {!drill && !chords && <label className="inline">Timing<select value={mode} disabled={playing} onChange={(e) => setMode(e.target.value as typeof mode)}>
          <option value="jam_sync">With the track</option><option value="dtw_practice">At my own pace</option>
        </select></label>}
        {!drill && (loop.from > 0 || loop.to > 0) && <button className="tool" disabled={playing} onClick={() => setLoop({ from: 0, to: 0 })}>
          {loop.to ? 'Clear loop' : 'From the beginning'}</button>}
      </div>

      <div className="heard" aria-live="polite">
        <span className={`heard-note${readout?.faded ? ' faded' : ''}${readout ? '' : ' idle'}`}
          style={{ color: readout ? stateColor(readout.state) : undefined }}>{readout?.big ?? 'Nothing heard'}</span>
        <span className="heard-sub">
          <span ref={timing} className="timing" />
          <span className={`armed${playing ? ' rec' : ''}`} title="What a take records">{instrumentInput === 'midi' ? 'MIDI in' : 'Mic in'}</span>
          {instrumentInput === 'audio' && <>
            <span className="level" title="Mic level: keep it in the green, touching yellow on loud notes"><span ref={meter} /></span>
            <button ref={clip} className="clip" aria-label="Clip light" title="Lights when the input clips"
              onClick={(e) => { e.currentTarget.classList.remove('on'); e.currentTarget.title = 'Lights when the input clips' }} />
          </>}
        </span>
      </div>
      {blocked && !playing && <p className="t-hint">{blocked}</p>}
    </div>
  )
}

// A drill's notation, large, with the note to play now lit as the click counts through it.
function DrillSheet({ drill, latest }: { drill: Drill; latest: RefObject<Telemetry | null> }) {
  const tokens = useRef<(HTMLSpanElement | null)[]>([])
  useEffect(() => {
    let raf = 0
    let current = -1
    const frame = () => {
      raf = requestAnimationFrame(frame)
      const j = latest.current?.jam
      const t = j?.tag?.kind === 'drill' ? j.elapsed_sec : -1
      const idx = drill.track.notes.findIndex((n) => t >= n.start_sec && t < n.start_sec + n.duration_sec)
      if (idx !== current) {
        tokens.current[current]?.classList.remove('now')
        tokens.current[idx]?.classList.add('now')
        current = idx
      }
    }
    raf = requestAnimationFrame(frame)
    return () => cancelAnimationFrame(raf)
  }, [drill, latest])
  return (
    <div className="drill-band">
      <span className="muted">{drill.title}, {Math.round(drill.tempo_bpm)} BPM, one bar of clicks first</span>
      <p className="drill-sheet" aria-label={`Notes: ${drill.notation}`}>
        {drill.notation.split(' ').map((w, i) => <span key={i} ref={(el) => { tokens.current[i] = el }}>{w}</span>)}
      </p>
    </div>
  )
}
