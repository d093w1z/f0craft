import { useEffect, useRef, useState } from 'react'
import { api } from './api'
import { drawFretboard, drawHarp, drawKeyboard, expectedAt, drawPitchScope, drawScope, scopeValue, stateColor, type NoteBar, type PitchPoint,
         type ScopePoint, SCOPE_SECONDS } from './draw'
import { chordName, chordTones, guitarPositions, HARP_KEYS, HARP_LAYOUTS, harpTab, noteName, prettyChord, profile, PROFILES,
         type HarpLayout } from './instrument'
import { Menu, Palette, toast, Toasts, useCommands } from './commands'
import { Value } from './Value'
import Studio from './Studio'
import { currentTheme, setTheme, setUiScale, THEMES, uiScale, type ThemeName } from './theme'
import { connect, epochMs, jamSongTime, type AudioDevice, type Calibration, type CommandResult, type Harmonica, type InstrumentKind,
         type SessionTake, type Telemetry } from './telemetry'

export type StudioPart = { track_id: string; notes: { pitch_midi: number; start_sec: number; duration_sec: number }[]
                           chords: { root: string; quality: string; start_sec: number; end_sec: number }[] } | null

// ?probe=1: report when each MIDI note-on and pitch onset is drawn, for the latency gate.
const PROBE = new URLSearchParams(location.search).has('probe')

const MAP_LABEL: Partial<Record<InstrumentKind, string>> = {
  keyboard: 'Keyboard: held keys, and the note being heard outlined',
  piano: 'Keyboard: the note being heard outlined',
  harmonica: 'Harmonica holes: blow above, draw below, bends beyond; the note being heard lit',
  guitar: 'Fretboard: every place the note being heard can be played',
  chords: 'The notes of the chord being heard, from its root up',
}

export type Instrument = { kind: InstrumentKind; key: string; layout?: HarpLayout }  // layout: none is the plain Richter
export type Panel = Pick<Telemetry, 'calibration' | 'transport_state' | 'song_time_sec' | 'stats' | 'jam' | 'audio_links' | 'audio_devices' | 'sample_rate'>

const saved = (): Instrument => {
  try {
    const v = JSON.parse(localStorage.getItem('f0craft.instrument') ?? '')
    if (PROFILES.some((p) => p.kind === v.kind) && HARP_KEYS.includes(v.key)) return v
  } catch { /* first visit */ }
  return { kind: 'harmonica', key: 'C' }
}

export type Readout = { big: string; detail: string; cents: string; hz: string; state: string; faded?: boolean } | null
const HOLD_MS = 800  // the last note stays up, dimmed, through short gaps (breaths, decays, re-picks)

const cents = (c: number) => `${c >= 0 ? '+' : '−'}${Math.abs(c).toFixed(0)} ¢`
const describeHarp = (h: Harmonica) =>
  `${h.breath}${h.bend_semitones < 0 ? `, ${-h.bend_semitones} semitone bend` : h.bend_semitones > 0
    ? h.layout === 'chromatic' ? ', slide in' : h.breath === 'blow' ? ', overblow' : ', overdraw' : ''}${h.ambiguous ? h.guided ? ' (the hole the part expects)' : ' (or the same pitch elsewhere)' : ''}`
const describeGuitar = (midi: number) => {
  const pos = guitarPositions(midi).slice(0, 3).map((p) => {
    const [s, f] = p.split(':')
    return f === '0' ? `string ${s} open` : `string ${s} fret ${f}`
  })
  return pos.length ? pos.join(', or ') : 'below the low E string'
}
const portLabel = (port: string) => port.split(':')[0]
// A capture port as a person would name it: the device, and the channel when it has several.
const CHANNEL: Record<string, string> = { FL: 'left', FR: 'right', MONO: 'mono' }
const inputLabel = (port: string, devices: AudioDevice[]) => {
  const [dev, p = ''] = port.split(':')
  const ch = p.replace(/^capture_/, '')
  return (devices.find((d) => d.name === dev)?.ports.length ?? 2) > 1 ? `${dev}, ${CHANNEL[ch] ?? ch.replace(/^AUX(\d+)$/, (_, n) => `channel ${+n + 1}`)}` : dev
}
type AudioChoice = { input: string; output: string }
const savedAudio = (): AudioChoice => {
  try { return { input: '', output: '', ...JSON.parse(localStorage.getItem('f0craft.audio') ?? '{}') } } catch { return { input: '', output: '' } }
}

function readoutFor(inst: Instrument, t: Telemetry | null, held: number[]): Readout {
  if (inst.kind === 'keyboard') {
    if (!held.length) return null
    const sorted = [...held].sort((a, b) => a - b)
    const chord = chordName(sorted)
    const c = t?.midi_controls, bend = c?.pitch_bend_cents ?? 0
    const detail = [chord ? sorted.map(noteName).join(' ') : '', c?.sustain ? 'pedal down' : ''].filter(Boolean).join(', ')
    return { big: chord ?? sorted.map(noteName).join(' '), detail, cents: Math.abs(bend) >= 1 ? cents(bend) : '', hz: '',
             state: Math.abs(bend) >= 1 ? 'bend' : 'stable' }
  }
  if (inst.kind === 'chords') {
    const c = t?.chord
    if (!c) return null
    const close = c.alternative.confidence > 0.25 && c.alternative.confidence > c.confidence / 2
    return { big: prettyChord(c.symbol), detail: `${chordTones(c).map((n) => noteName(n).replace(/-?\d+$/, '')).join(' ')}${close ? `, or ${prettyChord(c.alternative.symbol)}` : ''}`,
             cents: '', hz: '', state: c.confidence < 0.5 ? 'transition' : 'stable' }
  }
  const a = t?.audio_input
  if (!a?.pitched || a.midi_float === null) return null
  const midi = Math.round(a.midi_float)
  const base = { cents: cents(a.cents_offset ?? 0), hz: `${a.freq_hz!.toFixed(1)} Hz` }
  if (inst.kind === 'harmonica') {
    const h = a.harmonica
    return h ? { big: harpTab(h, inst.layout), detail: `${noteName(midi)}, ${describeHarp(h)}`, ...base, state: h.state }
             : { big: noteName(midi), detail: 'not on this harp', ...base, state: 'unpitched' }
  }
  const off = a.cents_offset ?? 0
  const tune = Math.abs(off) < 10 ? 'in tune' : `${Math.abs(off).toFixed(0)} cents ${off > 0 ? 'sharp' : 'flat'}`
  return { big: noteName(midi), detail: inst.kind === 'guitar' ? describeGuitar(midi) : tune, ...base,
           state: a.harmonica?.state ?? 'stable' }
}

// A chord lane as notes, for the keyboard's "play now" and "next" marks.
const chordNotes = (chords: NonNullable<StudioPart>['chords']) => chords.flatMap((c) =>
  chordTones(c).map((pitch_midi) => ({ pitch_midi, start_sec: c.start_sec, duration_sec: c.end_sec - c.start_sec })))

type View = 'live' | 'studio' | 'setup'
const VIEWS: [View, string][] = [['live', 'Live'], ['studio', 'Studio'], ['setup', 'Setup']]

export default function App() {
  const [view, setViewState] = useState<View>(() => (localStorage.getItem('f0craft.view') as View) || 'studio')
  const setView = (v: View) => { setViewState(v); localStorage.setItem('f0craft.view', v) }
  const latest = useRef<Telemetry | null>(null)
  // Every note seen since the last drawn frame. Telemetry can carry a note-on and its note-off
  // between two animation frames (a grace note, or a busy browser); latching keeps each note
  // on screen for at least one frame.
  type Note = Telemetry['active_midi_notes'][number]
  const sinceLastFrame = useRef(new Map<string, Note>())
  const harpScope = useRef<ScopePoint[]>([])
  const pitchScope = useRef<PitchPoint[]>([])
  const bars = useRef(new Map<string, NoteBar>())
  const keyboardEl = useRef<HTMLCanvasElement>(null)
  const studioPart = useRef<StudioPart>(null)  // the part the Studio shows, for the keyboard's expected notes
  const scopeEl = useRef<HTMLCanvasElement>(null)
  const engine = useRef<ReturnType<typeof connect> | null>(null)

  const [instrument, setInstrumentState] = useState<Instrument>(saved)
  const inst = useRef(instrument)
  const [connected, setConnected] = useState(false)
  const [readout, setReadout] = useState<Readout>(null)
  const [panel, setPanel] = useState<Panel | null>(null)
  const [result, setResult] = useState<CommandResult | null>(null)
  const [takes, setTakes] = useState<SessionTake[]>([])  // every one handed in: several can arrive at once

  const send = (action: string, params?: object) => engine.current?.send(action, params)
  const setInstrument = (i: Instrument) => {
    inst.current = i
    setInstrumentState(i)
    localStorage.setItem('f0craft.instrument', JSON.stringify(i))
    send('set_instrument', i)
    harpScope.current = []
    pitchScope.current = []
  }

  useEffect(() => {
    engine.current = connect({
      onTelemetry: (t) => {
        latest.current = t
        for (const n of t.active_midi_notes) sinceLastFrame.current.set(`${n.on_sample}:${n.note}`, n)
      },
      onResult: setResult,
      onTake: (t) => setTakes((all) => [...all, t]),
      onStatus: (up) => {
        setConnected(up)
        if (up) engine.current?.send('set_instrument', inst.current)  // a restarted engine follows the UI's choice
        const audio = savedAudio()
        if (up && (audio.input || audio.output)) engine.current?.send('set_audio_devices', audio)  // and the devices chosen in Setup
        if (up) engine.current?.send('send_takes')  // played while no tab was there to save them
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
    let shown: Readout = null, heardAt = 0
    let chordNow: { symbol: string; on: number } | null = null
    let lastPanel = 0
    const acked = new Set<string>()

    const frame = () => {
      raf = requestAnimationFrame(frame)
      const t = latest.current
      const a = t?.audio_input ?? null
      const sr = t?.sample_rate ?? 48000
      const now = t ? t.sample_clock / sr : 0
      const kind = inst.current.kind
      if (a && a.sample_index !== lastSample) {
        lastSample = a.sample_index
        const at = a.sample_index / sr
        harpScope.current.push({ t: at, y: scopeValue(a), state: a.harmonica?.state ?? 'unpitched',
                                 hole: a.harmonica?.hole ?? null, breath: a.harmonica?.breath ?? null })
        pitchScope.current.push({ t: at, midi: a.pitched ? a.midi_float : null, state: a.harmonica?.state ?? 'stable' })
        const cut = at - SCOPE_SECONDS
        while (harpScope.current.length && harpScope.current[0].t < cut) harpScope.current.shift()
        while (pitchScope.current.length && pitchScope.current[0].t < cut) pitchScope.current.shift()
      }
      // A heard chord is shown as its notes, held for as long as it sounds.
      const c = kind === 'chords' ? t?.chord ?? null : null
      if (c?.symbol !== chordNow?.symbol) chordNow = c && { symbol: c.symbol, on: c.sample_index }
      const sounding: Note[] = kind !== 'chords' ? t?.active_midi_notes ?? []
        : c && chordNow ? chordTones(c).map((note) => ({ note, velocity: Math.round(40 + 87 * c.confidence), held_ms: 0, on_sample: chordNow!.on, song_time_sec: null })) : []
      if (kind === 'chords') sinceLastFrame.current.clear()
      for (const n of sounding) sinceLastFrame.current.set(`${n.on_sample}:${n.note}`, n)
      const notes = [...sinceLastFrame.current.values()]  // still held + pressed and released since last frame
      sinceLastFrame.current.clear()

      // MIDI notes as bars on the pitch scope: open while held, closed when released, following the pitch wheel.
      const wheel = (t?.midi_controls?.pitch_bend_cents ?? 0) / 100
      const held = new Set(sounding.map((n) => `${n.on_sample}:${n.note}`))
      for (const n of notes) {
        const id = `${n.on_sample}:${n.note}`
        if (!bars.current.has(id)) bars.current.set(id, { note: n.note, on: n.on_sample / sr, off: null })
      }
      for (const [id, b] of bars.current) {
        if (b.off === null && !held.has(id)) b.off = now
        if (b.off === null && kind !== 'chords' && (b.bend || Math.abs(wheel) >= 0.01)) {
          b.bend ??= [[b.on < now - 0.1 ? now : b.on, b.on < now - 0.1 ? 0 : wheel]]  // struck with the wheel already moved, or moved since
          if (b.bend[b.bend.length - 1][1] !== wheel) b.bend.push([now, wheel])
        }
        if (b.off !== null && b.off < now - SCOPE_SECONDS) bars.current.delete(id)
      }

      if (scopeEl.current) {
        if (kind === 'harmonica') drawScope(scopeEl.current, harpScope.current, now)
        else drawPitchScope(scopeEl.current, pitchScope.current, [...bars.current.values()], now)
      }
      const heard = kind !== 'keyboard' && a?.pitched && a.midi_float !== null ? Math.round(a.midi_float) : null
      if (keyboardEl.current) {
        if (kind === 'harmonica') drawHarp(keyboardEl.current, inst.current.key, a?.pitched ? a.harmonica : null)
        else if (kind === 'guitar') drawFretboard(keyboardEl.current, heard, a?.harmonica?.state ?? 'stable')
        else {
          const p = studioPart.current, j = t?.jam
          const due = p && j && j.tag?.track_id === p.track_id && j.elapsed_sec >= -2
            ? expectedAt(kind === 'chords' ? chordNotes(p.chords) : p.notes, jamSongTime(j)) : undefined
          drawKeyboard(keyboardEl.current, notes, heard, due)
        }
      }

      let next = readoutFor(inst.current, t, (t?.active_midi_notes ?? []).map((n) => n.note))
      if (next) [shown, heardAt] = [next, performance.now()]
      else if (shown && performance.now() - heardAt < HOLD_MS) next = { ...shown, faded: true }
      const sig = JSON.stringify(next)
      if (sig !== lastReadout) {
        lastReadout = sig
        setReadout(next)
      }
      if (t && performance.now() - lastPanel > 100) {
        lastPanel = performance.now()
        setPanel({ calibration: t.calibration, transport_state: t.transport_state, song_time_sec: t.song_time_sec,
                   stats: t.stats, jam: t.jam, audio_links: t.audio_links, audio_devices: t.audio_devices, sample_rate: t.sample_rate })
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

  const cal = panel?.calibration
  const prof = profile(instrument.kind)
  const busy = !!panel && panel.transport_state !== 'stopped'

  // Calibration is kept per audio setup: save a fresh measurement, and reuse a saved one
  // when the engine starts uncalibrated on the same input, rate and buffer size.
  const calSynced = useRef('')
  useEffect(() => {
    if (!connected) calSynced.current = ''
    if (!cal || !connected || !cal.device_name) return  // no mic connected: no device to key on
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

  const links = panel?.audio_links
  const output = links?.outputs ? links.output_port : ''
  const lastOutput = useRef(output)
  useEffect(() => {  // the engine moved to another output (a headset plugged in, say)
    if (lastOutput.current && output && output !== lastOutput.current) toast(`Now playing to ${portLabel(output)}`)
    lastOutput.current = output || lastOutput.current
  }, [output])

  useEffect(() => {
    if (result?.action === 'set_audio_devices' && !result.ok) toast(`Could not switch the audio device: ${result.detail}`)
  }, [result])
  const chooseAudio = (change: Partial<AudioChoice>) => {
    const next = { input: links?.input_choice ?? '', output: links?.output_choice ?? '', ...change }
    localStorage.setItem('f0craft.audio', JSON.stringify(next))
    send('set_audio_devices', next)
  }
  const inputs = panel?.audio_devices?.inputs ?? [], outputs = panel?.audio_devices?.outputs ?? []

  const muted = !!panel?.stats.output_muted
  useEffect(() => {
    if (muted) toast('The engine muted its output: the mix went invalid or ran away. Play again to unmute; if it repeats, stop F0Craft and start it again.')
  }, [muted])

  useCommands('app', () => [
    ...VIEWS.map(([v, name]) => ({ label: `Go to ${name}`, keys: `Alt+${VIEWS.findIndex(([x]) => x === v) + 1}`, run: () => setView(v) })),
    ...THEMES.map(([k, name]) => ({ label: `Theme: ${name}`, run: () => setTheme(k), off: currentTheme() === k })),
    { label: 'Calibrate latency', run: () => { setView('setup'); send('start_calibration') }, off: !connected || busy },
    ...PROFILES.map((p) => ({ label: `Instrument: ${p.label}`, run: () => setInstrument({ ...instrument, kind: p.kind }),
                              off: busy || p.kind === instrument.kind })),
  ])
  useEffect(() => {  // Alt+1, 2, 3: the views
    const onKey = (e: KeyboardEvent) => {
      const i = e.altKey && !e.ctrlKey && !e.metaKey ? ['Digit1', 'Digit2', 'Digit3'].indexOf(e.code) : -1
      if (i >= 0) { e.preventDefault(); setView(VIEWS[i][0]) }
    }
    window.addEventListener('keydown', onKey)
    return () => window.removeEventListener('keydown', onKey)
  }, [])
  const status = !connected ? { text: 'The engine is not running: start F0Craft with ./f0craft', warn: false }
    : !links ? { text: 'Engine connected', warn: false }
    : prof.input === 'audio' && !links.mic ? { text: 'No microphone connected. Check that your audio interface is plugged in.', warn: true }
    : !links.outputs ? { text: 'No audio output connected. Check that your audio interface is plugged in.', warn: true }
    : { text: prof.input === 'audio' ? `Listening on ${portLabel(links.mic_port)}` : `Playing to ${portLabel(links.output_port)}`, warn: false }

  return (
    <div className="app">
      <header className="topbar">
        <span className="brand">F0Craft</span>
        <nav className="views" aria-label="Views">
          {VIEWS.map(([v, name], i) => (
            <button key={v} className={`view-tab${view === v ? ' on' : ''}`} aria-current={view === v ? 'page' : undefined}
              onClick={() => setView(v)} title={`${name} (Alt+${i + 1})`}>{name}</button>
          ))}
        </nav>
        <label className="inline">
          Instrument
          <select value={instrument.kind} disabled={busy}
            onChange={(e) => setInstrument({ ...instrument, kind: e.target.value as InstrumentKind })}>
            {PROFILES.map((p) => <option key={p.kind} value={p.kind}>{p.label}</option>)}
          </select>
        </label>
        {instrument.kind === 'harmonica' && (
          <label className="inline">
            Key
            <select value={instrument.key} disabled={busy} onChange={(e) => setInstrument({ ...instrument, key: e.target.value })}>
              {HARP_KEYS.map((k) => <option key={k}>{k}</option>)}
            </select>
          </label>
        )}
        {instrument.kind === 'harmonica' && (
          <label className="inline">
            Layout
            <select value={instrument.layout ?? 'richter'} disabled={busy}
              onChange={(e) => setInstrument({ ...instrument, layout: e.target.value as HarpLayout })}>
              {HARP_LAYOUTS.map((l) => <option key={l.layout} value={l.layout}>{l.label}</option>)}
            </select>
          </label>
        )}
        <span className="spacer" />
        <button className="chip" onClick={() => window.dispatchEvent(new KeyboardEvent('keydown', { key: 'k', ctrlKey: true }))}
          title="Every command, by name (Ctrl+K)">Commands <kbd>Ctrl K</kbd></button>
        <button className={`chip${cal?.state === 'done' ? '' : ' warn'}`} onClick={() => setView('setup')}
          title="Round-trip latency: timing scores are corrected by it">
          {cal?.state === 'done' ? `Latency ${cal.round_trip_ms.toFixed(0)} ms` : connected ? 'Not calibrated' : 'Latency'}</button>
        <button className={`chip status${connected && !status.warn ? ' on' : ''}${status.warn ? ' warn' : ''}`} role="status"
          onClick={() => setView('setup')}>{status.text}</button>
      </header>

      <section className="live" hidden={view !== 'live'} aria-label="Live">
        <div className="live-main">
          <div className={`readout${readout?.faded ? ' faded' : ''}`} aria-live="polite">
            {readout ? (
              <>
                <p className="tab" style={{ color: stateColor(readout.state) }}>{readout.big}</p>
                {readout.detail && <p className="detail">{readout.detail}</p>}
                {readout.cents && <p className="numbers"><span>{readout.cents}</span><span>{readout.hz}</span></p>}
                {instrument.kind === 'harmonica' && <p className="state">{readout.state.replace('_', ' ')}</p>}
              </>
            ) : (
              <p className="idle">{prof.hint}</p>
            )}
          </div>
          <canvas ref={scopeEl} className="scope"
            aria-label={instrument.kind === 'harmonica' ? 'Pitch relative to the reed, last six seconds' : 'Pitch over the last six seconds'} />
        </div>
        <canvas ref={keyboardEl} className={`map ${instrument.kind}`} aria-label={MAP_LABEL[instrument.kind] ?? MAP_LABEL.keyboard} />
        <p className="hint">{MAP_LABEL[instrument.kind] ?? MAP_LABEL.keyboard}.{prof.kind === 'keyboard' || prof.kind === 'piano' ? ' While the Studio plays a part, the key to play now is filled in blue and the next one dashed.'
          : instrument.kind === 'chords' ? ' While the Studio plays a song, the chord to play now is filled in blue and the next one dashed.' : ' The Studio shows the same note while you play along.'}</p>
      </section>

      <Studio hidden={view !== 'studio'} connected={connected} panel={panel} latest={latest} instrument={instrument} send={send}
              takes={takes} result={result} readout={readout} part={studioPart} />

      <section className="setup" hidden={view !== 'setup'} aria-label="Setup">
        <div className="setup-col">
          <h2>Latency</h2>
          <CalibrationView cal={cal} />
          <button className="primary" onClick={() => send('start_calibration')} disabled={!connected || cal?.state === 'running' || busy}>
            {cal?.state === 'running' ? 'Calibrating…' : cal?.state === 'done' ? 'Calibrate again' : 'Calibrate'}
          </button>
          <p className="hint">Hold the mic near the speaker or an earcup. The engine plays five short beeps and times
            how long each takes to come back. Timing scores need this once per audio setup; it is saved for that setup.</p>
        </div>
        <div className="setup-col">
          <h2>Audio and MIDI</h2>
          <dl className="facts">
            <div><dt>Engine</dt><dd>{connected ? 'connected' : 'not running'}</dd></div>
            {links && <div><dt>Microphone</dt><dd>
              <select value={links.input_choice ?? ''} disabled={busy || cal?.state === 'running'} aria-label="Microphone"
                onChange={(e) => chooseAudio({ input: e.target.value })}>
                <option value="">Automatic{links.mic && !links.input_choice ? `: ${inputLabel(links.mic_port, inputs)}` : ''}</option>
                {inputs.flatMap((d) => d.ports.map((p) => <option key={p} value={p}>{inputLabel(p, inputs)}</option>))}
                {links.input_choice && !inputs.some((d) => d.ports.includes(links.input_choice!)) &&
                  <option value={links.input_choice}>{inputLabel(links.input_choice, inputs)} (unplugged)</option>}
              </select>
              {!links.mic && <span className="error"> not connected</span>}</dd></div>}
            {links && <div><dt>Output</dt><dd>
              <select value={links.output_choice ?? ''} disabled={busy} aria-label="Output"
                onChange={(e) => chooseAudio({ output: e.target.value })}>
                <option value="">Automatic{links.outputs && !links.output_choice ? `: ${portLabel(links.output_port)}` : ''}</option>
                {outputs.map((d) => <option key={d.name} value={d.name}>{d.name}</option>)}
                {links.output_choice && !outputs.some((d) => d.name === links.output_choice) &&
                  <option value={links.output_choice}>{links.output_choice} (unplugged)</option>}
              </select>
              {!links.outputs && <span className="error"> not connected</span>}</dd></div>}
            {panel && <div><dt>Buffer</dt><dd>{panel.stats.buffer_size} samples, {(panel.stats.buffer_size / panel.sample_rate * 1000).toFixed(1)} ms</dd></div>}
            {panel?.stats.limited_periods !== undefined && <div><dt>Output guard</dt><dd>
              {muted ? <span className="error">muted: the mix went invalid</span>
                : panel.stats.limited_periods ? `held ${panel.stats.limited_periods} loud moments under full scale` : 'nothing to catch so far'}</dd></div>}
            {panel && <div><dt>Dropped</dt><dd>{panel.stats.input_drops} audio, {panel.stats.midi_drops} MIDI
              {panel.stats.input_drops + panel.stats.midi_drops > 0 && <span className="muted"> (a busy machine; scores may suffer)</span>}</dd></div>}
            <div><dt>Listening for</dt><dd>{prof.label}{instrument.kind === 'harmonica' ? ` in ${instrument.key}` : ''}, from {prof.input === 'midi' ? 'MIDI' : 'the microphone'}</dd></div>
          </dl>
          <p className="hint"><code>./f0craft</code> starts everything: the engine, the library and this page. The
            instrument above sets how the engine listens.</p>
        </div>
        <Appearance />
        <Shortcuts />
      </section>
      <Palette />
      <Toasts />
      <Menu />
    </div>
  )
}

const SHORTCUTS: [string, string][] = [
  ['Ctrl K', 'every command, by name'], ['Space', 'play or stop'], ['L', 'loop on or off'], ['E', 'practise or edit'], ['Alt 1, 2, 3', 'Live, Studio, Setup'],
  ['Z', 'fit the song'], ['+ −, Ctrl wheel', 'zoom'], ['Shift wheel', 'scroll along the song'], ['Ctrl Z, Ctrl Shift Z', 'undo, redo'],
  ['Delete', 'while editing: remove the selection'], ['Arrows', 'nudge notes; Shift for an octave'], ['Shift click, drag a box', 'select several notes'],
  ['Alt drag', 'copy notes, or place without snapping'], ['Double-click a lane', 'add a note, chord or section'],
  ['Double-click a number', 'reset it'], ['Esc', 'clear the selection'],
]

function Shortcuts() {
  return (
    <div className="setup-col">
      <h2>Keyboard shortcuts</h2>
      <dl className="facts shortcuts">
        {SHORTCUTS.map(([k, what]) => <div key={k}><dt><kbd>{k}</kbd></dt><dd>{what}</dd></div>)}
      </dl>
    </div>
  )
}

function Appearance() {
  const [name, setName] = useState<ThemeName>(currentTheme)
  const [stopInPlace, setStopInPlace] = useState(() => localStorage.getItem('f0craft.stopInPlace') === '1')
  const [scale, setScale] = useState(uiScale)
  return (
    <div className="setup-col">
      <h2>Preferences</h2>
      <label className="inline">Theme<select value={name} onChange={(e) => { const t = e.target.value as ThemeName; setTheme(t); setName(t) }}>
        {THEMES.map(([k, label]) => <option key={k} value={k}>{label}</option>)}
      </select></label>
      <p className="hint">High contrast pushes text, lines and the grid further apart, for bright rooms or tired eyes.</p>
      <span className="inline">Size<Value label="Interface size" value={scale} min={0.8} max={1.5} step={0.05} reset={1}
        onChange={(v) => { setScale(v); setUiScale(v) }} format={(v) => `${Math.round(v * 100)}%`} parse={(s) => parseFloat(s) / 100} /></span>
      <label className="inline">When you stop<select value={stopInPlace ? '1' : '0'}
        onChange={(e) => { localStorage.setItem('f0craft.stopInPlace', e.target.value); setStopInPlace(e.target.value === '1') }}>
        <option value="0">Go back to the start marker</option><option value="1">Stay where you stopped</option>
      </select></label>
    </div>
  )
}

function CalibrationView({ cal }: { cal?: Calibration }) {
  if (!cal || cal.state === 'uncalibrated')
    return <p className="muted">Not calibrated yet.</p>
  if (cal.state === 'running')
    return <p className="big muted">{cal.bursts_attempted} of 5 beeps</p>
  if (cal.state === 'failed')
    return <p className="error">{cal.error}</p>
  return (
    <>
      <p className="big">{cal.round_trip_ms.toFixed(1)} ms</p>
      <p className="muted">
        {cal.source === 'stored'
          ? <>Round trip saved earlier for {cal.device_name ? portLabel(cal.device_name) : 'this setup'}.</>
          : <>Round trip, {cal.bursts_detected} of 5 beeps heard, spread {cal.spread_ms.toFixed(1)} ms.</>}{' '}
        The driver reports {cal.reported_ms.toFixed(1)} ms.
      </p>
    </>
  )
}
