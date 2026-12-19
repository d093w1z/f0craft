// f0craft-api (FastAPI on 127.0.0.1:8000): song library, sessions, lessons, calibration.
export const API_URL = new URLSearchParams(location.search).get('api') ?? 'http://127.0.0.1:8000/api/v1'

// status: the API's answer; 0 = it didn't answer.
export class ApiError extends Error {
  status: number
  constructor(message: string, status: number) { super(message); this.status = status }
}

// Why the server the library is on can't be used, when what was asked for came from the copies on this
// computer; '' when all is well.
export let serverAway = ''

export async function api<T>(path: string, init?: RequestInit & { json?: unknown }): Promise<T> {
  const { json, ...rest } = init ?? {}
  const res = await fetch(API_URL + path, json === undefined ? rest
    : { ...rest, body: JSON.stringify(json), headers: { 'Content-Type': 'application/json' } })
  const body = await res.json().catch(() => null)
  serverAway = res.headers.get('X-F0Craft-Away') ?? ''
  if (!res.ok) {
    const detail = body?.detail
    throw new ApiError(typeof detail === 'string' ? detail : `${res.status} ${res.statusText}`, res.status)
  }
  return body as T
}

export type TrackInfo = { track_id: string; role: string; instrument: string; provenance: string; algorithm: string | null; notes: number }
export type Song = { song_id: string; title: string; artist: string | null; source_type: string; audio_path: string | null; bpm: number | null;
                     musical_key: string | null; tracks: TrackInfo[] }
export type Job = { job_id: string; filename: string; state: 'queued' | 'running' | 'done' | 'failed' | 'cancelled'; song_id: string | null
                    error: string | null; stage: string | null; progress: number | null; created_at: string }

export type Summary = {
  composite_score: number
  note_accuracy: number
  matched: number
  reference_notes: number
  missed: number
  extra: number
  exact?: number  // chord takes: chords right down to the seventh
  timing_ms: { mean: number | null; mean_abs: number | null; std: number | null }
  intonation: { steady_rms_cents: number | null; bent_rms_cents: number | null } | null
}

// On a chord take (Report.instrument "chords") each entry is a chord of the song: symbol, what was heard
// most during it, and the share of its length that was right.
export type ReportNote = { ref_note_id: string; pitch_midi?: number; symbol?: string; heard?: string; share?: number; exact?: boolean; ref_start_sec: number; status: 'matched' | 'missed';
                           timing_offset_ms?: number; cents_error?: number }
export type Report = { summary: Summary; notes: ReportNote[]; instrument: string; mode: string }

// A stored take (practice session) of a song, newest first.
export type SessionRow = { session_id: string; reference_track_id: string; mode: string; composite_score: number;
                           note_accuracy: number; timing_error_ms: number; created_at: string; lesson_id: string | null
                           title: string | null; playback_rate: number; instrument: string | null }  // title: a name it was given

export type DrillNote = { note_id: string; pitch_midi: number; start_sec: number; duration_sec: number }
export type Drill = { title: string; instructions: string; notation: string; tempo_bpm: number;
                      track: { track_id: string; notes: DrillNote[] } }
export type Lesson = { lesson_id: string; feedback: string; drills: Drill[]; model: string;
                       instrument?: { kind: string; key: string; notation: string | null };  // absent on lessons from before P6
                       verification: { attempts: number; drills_rejected: number; notes_delivered: number } }
