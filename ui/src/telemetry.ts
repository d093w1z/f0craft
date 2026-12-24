// Client side of the f0craft-rt WebSocket protocol (spec §4.1).

export type Harmonica = {
  key: string
  layout?: 'richter' | 'overblow' | 'chromatic'
  tab?: string  // as the engine writes it: -4, -3'', 4o, -4+
  hole: number
  breath: 'blow' | 'draw'
  bend_semitones: number
  state: string // stable | vibrato | bend | bend_hold | transition | unpitched
  ambiguous: boolean
  guided?: boolean  // resolved to the hole the part expects here
}

// The chord the mic hears now (instrument "chords"); quality as UMDS writes it (maj, min7, ...).
export type HeardChord = { symbol: string; root: string; quality: string; confidence: number; sample_index: number
                           alternative: { symbol: string; confidence: number } }

export type AudioDevice = { name: string; ports: string[] }

export type AudioInput = {
  sample_index: number
  rms_db: number
  peak_db?: number // loudest sample since the last report, for the clip light
  pitched: boolean
  settled?: boolean // the last few readings agree; the first ones of an attack can be wrong
  freq_hz: number | null
  midi_float: number | null
  cents_offset: number | null
  confidence: number
  aligned_song_time_sec: number | null
  harmonica: Harmonica | null
}

export type Calibration = {
  state: 'uncalibrated' | 'running' | 'done' | 'failed'
  source: '' | 'measured' | 'stored'
  device_uid: string // input > output@rate/buffer: a stored calibration only applies to the same setup
  device_name: string
  round_trip_samples: number
  round_trip_ms: number
  spread_ms: number
  bursts_detected: number
  bursts_attempted: number
  error: string
  reported_ms: number
}

export type InstrumentKind = 'keyboard' | 'piano' | 'guitar' | 'harmonica' | 'voice' | 'melodic' | 'chords'

// Present while a jam runs: the region, how far in, which pass.
export type Jam = {
  loop: boolean
  region_start_sec: number
  region_end_sec: number
  elapsed_sec: number // since the region started; negative during the count-in
  pass: number        // 0 while counting in
  finished: boolean   // played through (not looping); the engine stops it a moment later
  bpm: number
  playback_rate: number // song seconds per played second: 0.5 = half speed
  audio_path: string  // '' for a click-only jam (drills)
  tag: JamTag | null
}

// Where in the song a jam is now, in song seconds (the region's start during the count-in).
export function jamSongTime(j: Jam): number {
  const len = j.region_end_sec - j.region_start_sec
  const pos = j.loop ? ((Math.max(0, j.elapsed_sec) % len) + len) % len : Math.min(Math.max(0, j.elapsed_sec), len)
  return j.region_start_sec + pos
}

// The UI's label for a jam, echoed back in session_take.
export type JamTag = { kind: 'song'; song_id: string; track_id: string; mode?: 'jam_sync' | 'dtw_practice'  // mode: how to score it
                       min_confidence?: number }  // notes less sure than this were hidden
  | { kind: 'drill'; song_id: string; track_id: string; title: string }

export type Telemetry = {
  type: 'telemetry'
  sample_clock: number
  sample_rate: number
  epoch_us: number
  song_time_sec: number | null
  transport_state: 'stopped' | 'count_in' | 'playing'
  jam: Jam | null
  instrument: { kind: InstrumentKind; key: string }
  audio_links: { mic: number; outputs: number; mic_port: string; output_port: string
                 input_choice?: string; output_choice?: string }  // chosen in Setup; '' = the first one found
  audio_devices?: { inputs: AudioDevice[]; outputs: AudioDevice[] }  // physical devices and their JACK ports
  audio_input: AudioInput | null
  active_midi_notes: { note: number; velocity: number; held_ms: number; on_sample: number; song_time_sec: number | null
                       sustained?: boolean }[]  // sustained: key released, held on by the pedal
  chord?: HeardChord | null
  midi_controls?: { pitch_bend_cents: number; bend_range_semitones: number; sustain: boolean; modulation: number }
  calibration: Calibration
  stats: { buffer_size: number; input_drops: number; midi_drops: number
           limited_periods?: number; output_muted?: boolean }  // the engine's output guard
}

// A UMDS track as the engine builds it; the API validates it.
export type UmdsTrack = { notes: unknown[] } & Record<string, unknown>

// Sent once when a jam stops: what was played, on the song's own timeline.
export type SessionTake = {
  type: 'session_take'
  take_id: string  // the engine keeps the take, and sends it again on send_takes, until take_saved names it
  reason: 'stopped' | 'finished' | 'speed'  // speed: the song goes on at another one, as another take
  tag: JamTag | null
  instrument: { kind: InstrumentKind; key: string }
  passes: number
  jam: { audio_path: string; loop_start_sec: number; loop_end_sec: number; loop: boolean; playback_rate: number
         start_sec?: number; end_sec: number }  // start_sec: where in the region it began
  compensation_ms: { mic: number; midi: number }
  calibrated: boolean
  takes: { midi?: UmdsTrack; audio?: UmdsTrack }
}

export type CommandResult = { type: 'command_result'; action: string; ok: boolean; detail: string }

export const ENGINE_URL = new URLSearchParams(location.search).get('engine') ?? 'ws://127.0.0.1:9001/stream'

// One socket, reconnecting every second while the engine is down.
export function connect(handlers: {
  onTelemetry: (t: Telemetry) => void
  onResult: (r: CommandResult) => void
  onTake: (t: SessionTake) => void
  onStatus: (connected: boolean) => void
}): { send: (action: string, params?: object) => void; close: () => void } {
  let ws: WebSocket | null = null
  let closed = false
  let retry: number | undefined

  const open = () => {
    ws = new WebSocket(ENGINE_URL)
    ws.onopen = () => handlers.onStatus(true)
    ws.onclose = () => {
      handlers.onStatus(false)
      if (!closed) retry = window.setTimeout(open, 1000)
    }
    ws.onmessage = (ev) => {
      const msg = JSON.parse(ev.data)
      if (msg.type === 'telemetry') handlers.onTelemetry(msg)
      else if (msg.type === 'command_result') handlers.onResult(msg)
      else if (msg.type === 'session_take') handlers.onTake({ ...msg, take_id: msg.take_id ?? crypto.randomUUID() })  // an engine from before P13 gives none
    }
  }
  open()
  return {
    send: (action, params = {}) => {
      if (ws?.readyState === WebSocket.OPEN) ws.send(JSON.stringify({ type: 'command', action, params }))
    },
    close: () => {
      closed = true
      window.clearTimeout(retry)
      ws?.close()
    },
  }
}

// Wall-clock milliseconds, same epoch as the engine's epoch_us.
export const epochMs = () => performance.timeOrigin + performance.now()
