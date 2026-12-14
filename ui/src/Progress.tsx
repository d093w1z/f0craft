// Score history and lesson level for one song (P10). One series: the song's takes, oldest
// first; drills are listed in the table but don't move the level, so they aren't plotted.
import { useEffect, useState } from 'react'
import { api } from './api'

type Row = { session_id: string; created_at: string; composite_score: number; note_accuracy: number;
             timing_error_ms: number; drill: boolean; playback_rate: number }
type Progress = { sessions: Row[]; best: number | null; recent_mean: number | null;
                  difficulty: { level: number; moves: [number, number][]; next: string } }

const W = 640, H = 190, L = 34, R = 12, T = 14, B = 24  // viewBox and plot margins
const when = (iso: string) => new Date(iso.endsWith('Z') || iso.includes('+') ? iso : `${iso}Z`)
  .toLocaleString([], { month: 'short', day: 'numeric', hour: '2-digit', minute: '2-digit' })

export default function ProgressView({ songId, refresh, onLevel }: { songId: string; refresh: number; onLevel: (l: number) => void }) {
  const [p, setP] = useState<Progress | null>(null)
  const [hover, setHover] = useState<number | null>(null)

  useEffect(() => {
    api<Progress>(`/progress?song_id=${songId}`).then((x) => { setP(x); onLevel(x.difficulty.level) }, () => setP(null))
  }, [songId, refresh])

  if (!p) return null
  const takes = p.sessions.filter((s) => !s.drill)
  const lvl = p.difficulty
  // The level after each take: moves are indexed by take.
  const movedAt = new Map(lvl.moves.map(([i, l]) => [i, l]))
  const x = (i: number) => L + (takes.length < 2 ? (W - L - R) / 2 : (i / (takes.length - 1)) * (W - L - R))
  const y = (v: number) => T + (1 - v / 100) * (H - T - B)
  const h = hover !== null ? takes[hover] : null

  return (
    <div className="progress-view">
      <div className="row stats">
        <p><span className="big">Level {lvl.level}</span> of 5</p>
        {p.best !== null && <p><span className="big">{Math.round(p.best)}</span> best</p>}
        {p.recent_mean !== null && <p><span className="big">{Math.round(p.recent_mean)}</span> average of the last {Math.min(5, takes.length)}</p>}
        <p className="muted">{takes.length ? `Drills are written at this level. ${cap(lvl.next)}; three under 50 move it down.`
          : 'Play the song to start your history. Three takes at 85 or above move drills up a level.'}</p>
      </div>
      {takes.length > 0 && (
        <div className="chart">
          <svg viewBox={`0 0 ${W} ${H}`} role="img" aria-label={`Score of each take, ${takes.length} takes, latest ${Math.round(takes[takes.length - 1].composite_score)}`}
               onMouseLeave={() => setHover(null)}>
            {[0, 50, 85, 100].map((v) => (
              <g key={v}>
                <line x1={L} x2={W - R} y1={y(v)} y2={y(v)} className={v === 50 || v === 85 ? 'threshold' : 'grid'} />
                <text x={L - 6} y={y(v)} className="axis" textAnchor="end" dominantBaseline="middle">{v}</text>
              </g>
            ))}
            <text x={W - R} y={y(85) + 12} className="axis" textAnchor="end">level up</text>
            <text x={W - R} y={y(50) + 12} className="axis" textAnchor="end">level down</text>
            {hover !== null && <line x1={x(hover)} x2={x(hover)} y1={T} y2={H - B} className="crosshair" />}
            <polyline points={takes.map((t, i) => `${x(i)},${y(t.composite_score)}`).join(' ')} className="series" />
            {takes.map((t, i) => (
              <g key={t.session_id}>
                <circle cx={x(i)} cy={y(t.composite_score)} r={hover === i ? 6 : 4} className="dot" />
                {movedAt.has(i) && <text x={x(i)} y={y(t.composite_score) - 10} className="move" textAnchor="middle">level {movedAt.get(i)}</text>}
                {/* hit area: the whole column, wider than the dot */}
                <rect x={x(i) - Math.max(12, (W - L - R) / Math.max(1, takes.length) / 2)} y={T}
                      width={Math.max(24, (W - L - R) / Math.max(1, takes.length))} height={H - T - B} fill="transparent"
                      tabIndex={0} aria-label={`Take ${i + 1}: ${Math.round(t.composite_score)}`}
                      onMouseEnter={() => setHover(i)} onFocus={() => setHover(i)} onBlur={() => setHover(null)} />
              </g>
            ))}
            <text x={L} y={H - 6} className="axis">Take 1</text>
            {takes.length > 1 && <text x={W - R} y={H - 6} className="axis" textAnchor="end">Take {takes.length}</text>}
          </svg>
          {h && hover !== null && (
            <div className={`tip${h.composite_score > 50 ? ' below' : ''}`}
                 style={{ left: `${(x(hover) / W) * 100}%`, top: `${(y(h.composite_score) / H) * 100}%` }}>
              <strong>{Math.round(h.composite_score)}</strong>
              <span>Take {hover + 1}, {when(h.created_at)}</span>
              <span>{Math.round(h.note_accuracy * 100)}% of notes{h.playback_rate !== 1 ? `, at ${Math.round(h.playback_rate * 100)}% speed` : ''}</span>
            </div>
          )}
        </div>
      )}
      {p.sessions.length > 0 && (
        <details>
          <summary>Show as a table</summary>
          <table>
            <thead><tr><th>When</th><th>What</th><th>Score</th><th>Notes</th><th>Timing</th><th>Speed</th></tr></thead>
            <tbody>
              {[...p.sessions].reverse().map((s) => (
                <tr key={s.session_id}>
                  <td>{when(s.created_at)}</td><td>{s.drill ? 'Drill' : 'Take'}</td><td>{Math.round(s.composite_score)}</td>
                  <td>{Math.round(s.note_accuracy * 100)}%</td><td>{Math.round(s.timing_error_ms)} ms</td>
                  <td>{Math.round(s.playback_rate * 100)}%</td>
                </tr>
              ))}
            </tbody>
          </table>
        </details>
      )}
    </div>
  )
}

const cap = (s: string) => s.charAt(0).toUpperCase() + s.slice(1)
