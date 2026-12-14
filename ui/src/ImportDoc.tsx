// A song being imported, shown as its own document from the moment the file is chosen: its file
// name, overall progress and each analysis stage as it happens (f0craft-api GET /jobs/{id}).
import type { Job } from './api'

// An import from file choice to song: job is null while the file uploads.
export type Import = { key: string; filename: string; job: Job | null; error: string; started: number; cancelling?: boolean }

// The analysis stages, in order, as core.analysis.pipeline.STAGES names them.
const STAGES: [string, string][] = [
  ['reading', 'Reading the file'], ['tempo', 'Tempo and beats'], ['separating', 'Separating the instruments'],
  ['splitting', 'Splitting guitar and piano from the rest'],
  ['transcribing_bass', 'Transcribing the bass'], ['transcribing_guitar', 'Transcribing the guitar'],
  ['transcribing_piano', 'Transcribing the piano'], ['transcribing_other', 'Transcribing the other instruments'],
  ['transcribing_vocals', 'Transcribing the vocals'], ['chords', 'Chords, sections and meter'],
]

export const importProgress = (i: Import) => i.job?.progress ?? 0

export function importStatus(i: Import): string {
  if (i.error) return 'Import failed'
  if (!i.job) return 'Uploading'
  if (i.job.state === 'queued') return 'Waiting for the import before it'
  return `${STAGES.find(([k]) => k === i.job!.stage)?.[1] ?? 'Starting'}, ${Math.round(importProgress(i) * 100)}%`
}

const clock = (sec: number) => `${Math.floor(sec / 60)}:${String(Math.floor(sec % 60)).padStart(2, '0')}`

export default function ImportDoc({ imp, now, onClose, onCancel }: { imp: Import; now: number; onClose: () => void; onCancel: () => void }) {
  const at = STAGES.findIndex(([k]) => k === imp.job?.stage)
  const p = importProgress(imp)
  return (
    <article className="import-doc" aria-label={`Importing ${imp.filename}`}>
      <h2>{imp.filename}</h2>
      <p className="muted">{imp.error ? 'This file could not be imported.'
        : `Analysing, ${clock((now - imp.started) / 1000)} so far. You can work on other songs meanwhile; this one opens when it is ready.`}</p>
      {!imp.error && <div className="import-bar" role="progressbar" aria-valuemin={0} aria-valuemax={100}
        aria-valuenow={Math.round(p * 100)} aria-valuetext={importStatus(imp)}><span style={{ width: `${p * 100}%` }} /></div>}
      <ol className="import-stages">
        <li className={imp.job ? 'done' : imp.error ? 'failed' : 'now'}>Uploading the file</li>
        {STAGES.map(([k, label], i) => {
          const state = at >= 0 ? (i < at ? 'done' : i === at ? (imp.error ? 'failed' : 'now') : '') : ''
          return <li key={k} className={state}>{label}</li>
        })}
      </ol>
      {!imp.error && imp.job && <button className="tool" onClick={onCancel} disabled={imp.cancelling}>
        {imp.cancelling ? 'Cancelling…' : 'Cancel the import'}</button>}
      {imp.error && <>
        <p className="error">{imp.error}</p>
        <button className="tool" onClick={onClose}>Close</button>
      </>}
    </article>
  )
}
