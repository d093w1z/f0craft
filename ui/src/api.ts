// f0craft-api (FastAPI on 127.0.0.1:8000): song library, sessions, lessons, calibration.
export const API_URL = new URLSearchParams(location.search).get('api') ?? 'http://127.0.0.1:8000/api/v1'

export async function api<T>(path: string, init?: RequestInit & { json?: unknown }): Promise<T> {
  const { json, ...rest } = init ?? {}
  const res = await fetch(API_URL + path, json === undefined ? rest
    : { ...rest, body: JSON.stringify(json), headers: { 'Content-Type': 'application/json' } })
  const body = await res.json().catch(() => null)
  if (!res.ok) {
    const detail = body?.detail
    throw new Error(typeof detail === 'string' ? detail : `${res.status} ${res.statusText}`)
  }
  return body as T
}

export type TrackInfo = { track_id: string; role: string; instrument: string; provenance: string; algorithm: string | null; notes: number }
export type Song = { song_id: string; title: string; artist: string | null; audio_path: string | null; bpm: number | null;
                     musical_key: string | null; tracks: TrackInfo[] }
export type Job = { job_id: string; state: 'queued' | 'running' | 'done' | 'failed'; song_id: string | null; error: string | null }

export type Summary = {
  composite_score: number
  note_accuracy: number
  matched: number
  reference_notes: number
  missed: number
  extra: number
  timing_ms: { mean: number | null; mean_abs: number | null; std: number | null }
  intonation: { steady_rms_cents: number | null; bent_rms_cents: number | null } | null
}

export type Drill = { title: string; instructions: string; tabs: string; tempo_bpm: number }
export type Lesson = { lesson_id: string; feedback: string; drills: Drill[]; model: string;
                       verification: { attempts: number; drills_rejected: number; tabs_delivered: number } }
