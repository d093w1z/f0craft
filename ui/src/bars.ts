// Where bars start, for moving through a song a bar at a time.
type Beat = { time_sec: number; is_downbeat: boolean }

/** The start of the bar before or after song time t: as detected, else of four beats at the tempo, else 4 s apart.
    Back goes to the start of this bar, or of the one before when that has only just begun. */
export function barFrom(t: number, dir: -1 | 1, beats: Beat[], bpm: number | null): number {
  const len = bpm ? 240 / bpm : 4, near = 0.4
  const starts = beats.filter((b) => b.is_downbeat).map((b) => b.time_sec)
  if (!starts.length) return dir > 0 ? (Math.floor(t / len + 1e-6) + 1) * len : Math.max(0, Math.floor((t - near) / len) * len)
  return dir > 0 ? starts.find((s) => s > t + 1e-3) ?? starts[starts.length - 1] : starts.findLast((s) => s <= t - near) ?? 0
}
