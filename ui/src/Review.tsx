// The studio's dock: each take and how it went, the coach's drills for it, and progress.
import type { Drill, Lesson, Report, Summary } from './api'
import { noteName, prettyChord } from './instrument'
import type { Mark } from './Arrangement'

export const signedMs = (x: number) => `${x >= 0 ? '+' : '−'}${Math.abs(x).toFixed(0)} ms`
export const ON_TIME_MS = 30  // the report's hit window, so live and report agree
const CHORD_ON_TIME_MS = 100   // a strum takes time, and so does hearing which chord it is

const markOf = (n: Report['notes'][number], onTime = n.symbol ? CHORD_ON_TIME_MS : ON_TIME_MS): Mark => {
  const off = n.timing_offset_ms ?? 0
  return n.status === 'missed' ? 'missed' : Math.abs(off) <= onTime ? 'hit' : off > 0 ? 'late' : 'early'
}

// Note by note, for drawing a take over the part. Looped takes carry the pass (n_0003#2): the
// pass with the most notes played is drawn, so a last pass cut short by Stop doesn't hide the rest.
export function marksOf(r: Report): Map<string, Mark> {
  const passes = new Map<string, Report['notes']>()
  for (const n of r.notes) {
    const k = n.ref_note_id.split('#')[1] ?? '1'
    passes.set(k, [...(passes.get(k) ?? []), n])
  }
  const best = [...passes.values()].sort((a, b) =>
    b.filter((n) => n.status === 'matched').length - a.filter((n) => n.status === 'matched').length)[0] ?? []
  return new Map(best.map((n) => [n.ref_note_id.split('#')[0], markOf(n)]))
}

export function ReportView({ r, audio }: { r: Report; audio: boolean }) {
  const s: Summary = r.summary
  const into = s.intonation
  const chords = r.instrument === 'chords'
  const passes = new Map<number, { hit: number; all: number }>()
  for (const n of r.notes) {
    const k = Number(n.ref_note_id.split('#')[1] ?? 1)
    const p = passes.get(k) ?? { hit: 0, all: 0 }
    p.all++
    if (n.status === 'matched') p.hit++
    passes.set(k, p)
  }
  return (
    <>
      <dl className="report">
        <div><dt>Score</dt><dd className="score">{Math.round(s.composite_score)}</dd></div>
        <div><dt>{chords ? 'Chords' : 'Notes'}</dt><dd>{s.matched} of {s.reference_notes}</dd>
          <dd className="muted">{s.missed} missed, {s.extra} extra</dd></div>
        <div><dt>Timing</dt><dd>{s.timing_ms.mean == null ? 'none' : signedMs(s.timing_ms.mean)}</dd>
          <dd className="muted">{s.timing_ms.mean == null ? '' : Math.abs(s.timing_ms.mean) < (chords ? 50 : 15) ? 'on the beat'  // chord changes are heard in 43 ms steps
            : s.timing_ms.mean > 0 ? 'late on average' : 'early on average'}</dd></div>
        {chords && <div><dt>On the right chord</dt><dd>{Math.round(100 * s.note_accuracy)}%</dd>
          <dd className="muted">of the time</dd></div>}
        {audio && into && <div><dt>Pitch</dt>
          <dd>{into.steady_rms_cents == null ? 'none' : `±${into.steady_rms_cents.toFixed(0)} ¢`}</dd>
          <dd className="muted">{into.bent_rms_cents != null ? `bends ±${into.bent_rms_cents.toFixed(0)} ¢` : 'average error'}</dd></div>}
      </dl>
      {passes.size > 1 && <p className="muted">{[...passes].map(([k, p]) => `Pass ${k}: ${p.hit} of ${p.all}`).join('. ')}.</p>}
      <div className="strip" role="img" aria-label={`${s.matched} of ${s.reference_notes} ${chords ? 'chords' : 'notes'} played; each in order`}>
        {r.notes.slice(0, 400).map((n, i) => {
          const m = markOf(n)
          if (n.symbol) {
            const got = n.status === 'missed' ? (n.heard ? `missed, heard ${prettyChord(n.heard)}` : 'missed')
              : `${n.timing_offset_ms == null ? '' : `${signedMs(n.timing_offset_ms)}, `}right for ${Math.round(100 * (n.share ?? 0))}%${n.exact === false ? `, heard as ${prettyChord(n.heard ?? '')}` : ''}`
            return <span key={i} className={m} title={`${prettyChord(n.symbol)} at ${n.ref_start_sec.toFixed(1)} s: ${got}`} />
          }
          const what = n.status === 'missed' ? 'missed' : `${signedMs(n.timing_offset_ms ?? 0)}${n.cents_error != null ? `, ${n.cents_error.toFixed(0)} ¢` : ''}`
          return <span key={i} className={m} title={`${noteName(n.pitch_midi!)} at ${n.ref_start_sec.toFixed(1)} s: ${what}`} />
        })}
      </div>
      <p className="legend"><i><span className="hit" /> on time</i> <i><span className="early" /> early</i> <i><span className="late" /> late</i>
        <i><span className="missed" /> missed.</i> The same marks are drawn on the {chords ? 'chord lane' : 'part'} above.</p>
    </>
  )
}

export function LessonView({ l, practising, onPractise, busy }: {
  l: Lesson; practising: string; onPractise: (d: Drill) => void; busy: boolean
}) {
  const what = l.instrument?.notation ?? 'note name'
  return (
    <div className="lesson">
      <p>{l.feedback}</p>
      {l.drills.length === 0 && <p className="error">No drill passed the check. Ask again.</p>}
      <ol>
        {l.drills.map((d) => (
          <li key={d.track.track_id} className={practising === d.track.track_id ? 'current' : ''}>
            <h4>{d.title} <span className="muted">at {Math.round(d.tempo_bpm)} BPM</span></h4>
            <p className="drill-tabs">{d.notation}</p>
            <p className="muted">{d.instructions}</p>
            <button className={practising === d.track.track_id ? 'tool' : 'primary small'} disabled={busy}
              onClick={() => onPractise(d)}>{practising === d.track.track_id ? 'Loaded in the studio' : 'Practise this drill'}</button>
          </li>
        ))}
      </ol>
      <p className="hint">Each {what} was checked against the instrument before it was shown
        {l.verification.drills_rejected ? `; ${l.verification.drills_rejected} drill failed and was left out` : ''}.</p>
    </div>
  )
}
