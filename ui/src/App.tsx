import { useEffect, useRef, useState } from 'react'
import { drawKeyboard, drawScope, scopeValue, stateColor, type ScopePoint, SCOPE_SECONDS } from './draw'
import { api } from './api'
import Practice from './Practice'
import { connect, epochMs, type Calibration, type CommandResult, type Harmonica, type SessionTake,
         type Telemetry } from './telemetry'

// ?probe=1: report when each MIDI note-on and pitch onset is drawn, for the latency gate.
const PROBE = new URLSearchParams(location.search).has('probe')
const KEYS = ['G', 'Ab', 'A', 'Bb', 'B', 'C', 'Db', 'D', 'Eb', 'E', 'F', 'F#']

// Harmonica tab: '-' marks a draw, one apostrophe per semitone of bend (-3'' = hole 3 draw, whole-step bend).
const tab = (h: Harmonica) => `${h.breath === 'draw' ? '−' : ''}${h.hole}${"'".repeat(-h.bend_semitones)}`
const describe = (h: Harmonica) =>
  `${h.breath}${h.bend_semitones ? `, ${-h.bend_semitones} semitone bend` : ''}${h.ambiguous ? ' (or the same pitch elsewhere)' : ''}`

type Readout = { tab: string; detail: string; cents: string; hz: string; state: string } | null

export default function App() {
  const latest = useRef<Telemetry | null>(null)
  // Every note seen since the last drawn frame. Telemetry can carry a note-on and its note-off
  // between two animation frames (a grace note, or a busy browser); latching keeps each note
  // on screen for at least one frame.
  type Note = Telemetry['active_midi_notes'][number]
  const sinceLastFrame = useRef(new Map<string, Note>())
  const scope = useRef<ScopePoint[]>([])
  const keyboardEl = useRef<HTMLCanvasElement>(null)
  const scopeEl = useRef<HTMLCanvasElement>(null)
  const engine = useRef<ReturnType<typeof connect> | null>(null)

  const [connected, setConnected] = useState(false)
  const [readout, setReadout] = useState<Readout>(null)
  const [panel, setPanel] = useState<Pick<Telemetry, 'calibration' | 'transport_state' | 'song_time_sec' | 'stats'> | null>(null)
  const [result, setResult] = useState<CommandResult | null>(null)
  const [key, setKey] = useState('C')
  const [jam, setJam] = useState({ audio_path: '', loop_start_sec: 0, loop_end_sec: 0, bpm: 0, metronome_enabled: false })
  const [take, setTake] = useState<SessionTake | null>(null)

  useEffect(() => {
    engine.current = connect({
      onTelemetry: (t) => {
        latest.current = t
        for (const n of t.active_midi_notes) sinceLastFrame.current.set(`${n.on_sample}:${n.note}`, n)
      },
      onResult: setResult,
      onTake: setTake,
      onStatus: (up) => {
        setConnected(up)
        if (up && PROBE) engine.current?.send('paint_ack', { kind: 'ready' })
      },
    })
    return () => engine.current?.close()
  }, [])

  useEffect(() => {
    let raf = 0
    let lastSample = -1
    let wasPitched = false
    let lastReadout = ''
    let lastPanel = 0
    const acked = new Set<string>()

    const frame = () => {
      raf = requestAnimationFrame(frame)
      const t = latest.current
      const a = t?.audio_input ?? null
      const sr = t?.sample_rate ?? 48000
      if (a && a.sample_index !== lastSample) {
        lastSample = a.sample_index
        scope.current.push({ t: a.sample_index / sr, y: scopeValue(a), state: a.harmonica?.state ?? 'unpitched',
                             hole: a.harmonica?.hole ?? null, breath: a.harmonica?.breath ?? null })
        const cut = a.sample_index / sr - SCOPE_SECONDS
        while (scope.current.length && scope.current[0].t < cut) scope.current.shift()
      }
      const now = t ? t.sample_clock / sr : 0
      if (scopeEl.current) drawScope(scopeEl.current, scope.current, now)
      for (const n of t?.active_midi_notes ?? []) sinceLastFrame.current.set(`${n.on_sample}:${n.note}`, n)
      const notes = [...sinceLastFrame.current.values()]  // still held + pressed and released since last frame
      sinceLastFrame.current.clear()
      if (keyboardEl.current) drawKeyboard(keyboardEl.current, notes)

      const h = a?.pitched ? a.harmonica : null
      const next: Readout = h && a
        ? { tab: tab(h), detail: describe(h), cents: `${a.cents_offset! >= 0 ? '+' : '−'}${Math.abs(a.cents_offset!).toFixed(0)} ¢`,
            hz: `${a.freq_hz!.toFixed(1)} Hz`, state: h.state }
        : null
      const sig = JSON.stringify(next)
      if (sig !== lastReadout) {
        lastReadout = sig
        setReadout(next)
      }
      if (t && performance.now() - lastPanel > 100) {
        lastPanel = performance.now()
        setPanel({ calibration: t.calibration, transport_state: t.transport_state, song_time_sec: t.song_time_sec, stats: t.stats })
      }

      if (PROBE && t) {
        const painted = epochMs()
        for (const n of notes) {
          const id = `m${n.on_sample}:${n.note}`
          if (acked.has(id)) continue
          acked.add(id)
          engine.current?.send('paint_ack', { kind: 'midi', note: n.note, on_sample: n.on_sample, painted_epoch_ms: painted })
        }
        if (a?.pitched && !wasPitched)
          engine.current?.send('paint_ack', { kind: 'pitch', sample_index: a.sample_index, midi_float: a.midi_float,
                                              painted_epoch_ms: painted })
        wasPitched = !!a?.pitched
      }
    }
    raf = requestAnimationFrame(frame)
    return () => cancelAnimationFrame(raf)
  }, [])

  const send = (action: string, params?: object) => engine.current?.send(action, params)
  const cal = panel?.calibration

  // Calibration is kept per audio setup: save a fresh measurement, and reuse a saved one
  // when the engine starts uncalibrated on the same input, rate and buffer size.
  const calSynced = useRef('')
  useEffect(() => {
    if (!connected) calSynced.current = ''
    if (!cal || !connected) return
    const sig = `${cal.device_uid}:${cal.state}:${cal.round_trip_samples}`
    if (calSynced.current === sig) return
    calSynced.current = sig
    const sr = latest.current?.sample_rate ?? 48000
    if (cal.state === 'done' && cal.source === 'measured')
      api('/hardware/calibration', { method: 'PUT', json: {
        device_uid: cal.device_uid, device_name: cal.device_name, sample_rate: sr,
        buffer_size: panel!.stats.buffer_size, input_latency_offset_ms: cal.round_trip_ms } }).catch(() => {})
    else if (cal.state === 'uncalibrated')
      api<{ input_latency_offset_ms: number }>(`/hardware/calibration?device_uid=${encodeURIComponent(cal.device_uid)}`)
        .then((p) => send('set_calibration', { round_trip_samples: Math.round(p.input_latency_offset_ms * sr / 1000) }),
              () => {})  // none stored for this setup yet
  }, [cal, connected])

  return (
    <main>
      <header>
        <h1>F0Craft</h1>
        <label className="key">
          Harp key
          <select value={key} onChange={(e) => { setKey(e.target.value); send('set_harmonica_key', { key: e.target.value }) }}>
            {KEYS.map((k) => <option key={k}>{k}</option>)}
          </select>
        </label>
        <p className={connected ? 'status on' : 'status'}>
          {!connected ? 'Waiting for f0craft-rt on port 9001'
            : panel ? `Engine connected, ${panel.stats.buffer_size}-sample buffer` : 'Engine connected'}
        </p>
      </header>

      <section className="live">
        <div className="readout" aria-live="polite">
          {readout ? (
            <>
              <p className="tab" style={{ color: stateColor(readout.state) }}>{readout.tab}</p>
              <p className="detail">{readout.detail}</p>
              <p className="numbers"><span>{readout.cents}</span><span>{readout.hz}</span></p>
              <p className="state">{readout.state.replace('_', ' ')}</p>
            </>
          ) : (
            <p className="idle">Play a note</p>
          )}
        </div>
        <canvas ref={scopeEl} className="scope" aria-label="Pitch relative to the reed, last six seconds" />
      </section>

      <canvas ref={keyboardEl} className="keyboard" aria-label="MIDI keyboard" />

      <section className="controls">
        <div className="panel">
          <h2>Latency</h2>
          <CalibrationView cal={cal} />
          <button onClick={() => send('start_calibration')} disabled={!connected || cal?.state === 'running'}>
            {cal?.state === 'running' ? 'Calibrating…' : 'Calibrate'}
          </button>
          <p className="hint">Put the mic near the speaker. The engine plays five short beeps and times how long each takes to come back.</p>
        </div>

        <div className="panel">
          <h2>Jam along</h2>
          <label>Audio file<input value={jam.audio_path} placeholder="/home/you/music/song.flac"
            onChange={(e) => setJam({ ...jam, audio_path: e.target.value })} /></label>
          <div className="row">
            <label>Loop from (s)<input type="number" min={0} step={0.1} value={jam.loop_start_sec}
              onChange={(e) => setJam({ ...jam, loop_start_sec: +e.target.value })} /></label>
            <label>to (s, 0 = end)<input type="number" min={0} step={0.1} value={jam.loop_end_sec}
              onChange={(e) => setJam({ ...jam, loop_end_sec: +e.target.value })} /></label>
            <label>BPM<input type="number" min={0} step={1} value={jam.bpm}
              onChange={(e) => setJam({ ...jam, bpm: +e.target.value })} /></label>
          </div>
          <label className="check"><input type="checkbox" checked={jam.metronome_enabled}
            onChange={(e) => setJam({ ...jam, metronome_enabled: e.target.checked })} />Click track with a one-bar count-in</label>
          <div className="row">
            {panel?.transport_state === 'stopped' || !panel
              ? <button onClick={() => send('start_jam', { ...jam, harmonica_key: key })} disabled={!connected || !jam.audio_path}>Play</button>
              : <button onClick={() => send('stop_jam')}>Stop</button>}
            <p className="transport">
              {panel?.transport_state === 'count_in' ? 'Counting in…'
                : panel?.song_time_sec != null ? `${panel.song_time_sec.toFixed(1)} s` : ''}
            </p>
          </div>
          {result && !result.ok && <p className="error">{result.action.replace('_', ' ')}: {result.detail}</p>}
        </div>

        <Practice take={take} harpKey={key} onSong={(song) => song && setJam((j) => ({
          ...j, audio_path: song.audio_path ?? '', bpm: song.bpm ? Math.round(song.bpm) : j.bpm, loop_start_sec: 0, loop_end_sec: 0 }))} />
      </section>
    </main>
  )
}

function CalibrationView({ cal }: { cal?: Calibration }) {
  if (!cal || cal.state === 'uncalibrated')
    return <p className="muted">Not calibrated yet. Timing scores need this once per audio setup.</p>
  if (cal.state === 'running')
    return <p className="big muted">{cal.bursts_attempted} of 5 beeps</p>
  if (cal.state === 'failed')
    return <p className="error">{cal.error}</p>
  return (
    <>
      <p className="big">{cal.round_trip_ms.toFixed(1)} ms</p>
      <p className="muted">
        {cal.source === 'stored'
          ? <>Round trip saved earlier for {cal.device_name}. Calibrate again if you changed the setup.</>
          : <>Round trip, {cal.bursts_detected} of 5 beeps heard, spread {cal.spread_ms.toFixed(1)} ms.</>}{' '}
        The driver reports {cal.reported_ms.toFixed(1)} ms.
      </p>
    </>
  )
}
