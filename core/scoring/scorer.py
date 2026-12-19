"""Performance scoring (spec §3.4): a user_take track against a reference track.

Modes:
`instrument` is how the take was heard: "midi", or "audio" for any instrument played into the
mic ("harmonica" is accepted as audio).

- jam_sync: strict timeline. Same pitch and |onset difference| <= tolerance (75 ms MIDI,
  120 ms audio); take times are already latency-compensated by f0craft-rt.
- dtw_practice: self-paced. Notes are aligned in order by dynamic programming over pitch
  (an edit-distance alignment: unlike plain DTW it can skip a missed or extra note instead of
  forcing a wrong-pitch pair). Rhythm is judged after fitting take_time = a*ref_time + b, so
  practising slower than the reference costs nothing; `tempo_ratio` reports 1/a.

Looped jams: the reference notes inside the loop are repeated once per pass, and take times
are continuous (loop_start + time since playback started), so pass k is compared with the
loop shifted by k loop lengths.

Composite (0-100): audio 40 % notes + 30 % timing + 30 % intonation; MIDI 50 % notes +
50 % timing/velocity. Velocity counts only against a reference whose velocities were played
(live_capture or human_verified): a transcription's velocities are guesses.
"""

from __future__ import annotations

import math

import numpy as np

from core.schema.umds import Note, Track
from core.scoring.midi_evaluator import _match, _stats

TOLERANCE_MS = {"midi": 75.0, "audio": 120.0, "harmonica": 120.0}
CENTS_PASS = {"steady": 25.0, "bent": 30.0}


def _expand(ref: Track, loop: tuple[float, float] | None, take_end: float) -> list[Note]:
    """Reference notes the take could have played: inside the loop, repeated per pass, up to take_end."""
    notes = sorted(ref.notes, key=lambda n: n.start_sec)
    if not loop:
        return [n for n in notes if n.start_sec < take_end]
    ls, le = loop
    period = le - ls
    inside = [n for n in notes if ls <= n.start_sec < le]
    out = []
    for k in range(max(1, math.ceil((take_end - ls) / period))):
        out += [n.model_copy(update={"note_id": f"{n.note_id}#{k + 1}", "start_sec": n.start_sec + k * period})
                for n in inside if n.start_sec + k * period < take_end]
    return out


def _line(x: np.ndarray, y: np.ndarray) -> tuple[float, float]:
    """y = a x + b through most of the points, whatever the rest do (Theil-Sen)."""
    i, j = np.triu_indices(len(x), 1)
    apart = x[j] != x[i]
    a = float(np.median((y[j] - y[i])[apart] / (x[j] - x[i])[apart])) if apart.any() else 1.0
    return a, float(np.median(y - a * x))


def _align(ref: list[Note], take: list[Note]) -> dict[int, int]:
    """In-order alignment with the most same-pitch pairs; of those, the one closest in time. One
    note missed from a repeated pitch would otherwise pair the rest with their neighbours."""
    late = _align_once(ref, take, None)
    if len(late) < 3:
        return late
    n, m = len(ref) - 1, len(take) - 1
    early = {n - i: m - j for i, j in reversed(_align_once(ref[::-1], take[::-1], None).items())}
    best, least = late, math.inf
    for pairs in (late, early):  # ties go to the later note, or to the earlier: each suggests a tempo
        for _ in range(3):
            x = np.array([ref[i].start_sec for i in pairs])
            y = np.array([take[j].start_sec for j in pairs.values()])
            a, b = _line(x, y)
            if a <= 0:
                break
            if (off := float(np.minimum(np.abs(y - a * x - b), 1.0).sum())) < least:
                best, least = pairs, off
            if (again := _align_once(ref, take, (a, b))) == pairs:
                break
            pairs = again
    return best


def _align_once(ref: list[Note], take: list[Note], line: tuple[float, float] | None) -> dict[int, int]:
    """Gap 1, mismatch 2 (= one gap each side), match 0: the minimum cost is then
    len(ref) + len(take) - 2 * matches, so it never trades a skip for a wrong-pitch pair. With a
    line (take time from reference time), distance from it breaks ties: over all pairs it adds
    less than 1, so it never costs a match."""
    n, m = len(ref), len(take)
    cost = np.zeros((n + 1, m + 1))
    cost[:, 0] = np.arange(n + 1)
    cost[0, :] = np.arange(m + 1)
    rp = np.array([r.pitch_midi for r in ref])
    tp = np.array([t.pitch_midi for t in take])
    pair = 2.0 * (rp[:, None] != tp[None, :])
    if line:
        due = line[0] * np.array([r.start_sec for r in ref]) + line[1]
        pair += np.minimum(np.abs(np.array([t.start_sec for t in take])[None, :] - due[:, None]), 1.0) / (min(n, m) + 1)
    # ponytail: O(n*m) Python loop over rows; fine for a practice take (hundreds of notes).
    for i in range(1, n + 1):
        sub = cost[i - 1, :-1] + pair[i - 1]
        row = cost[i]
        row[1:] = np.minimum(sub, cost[i - 1, 1:] + 1)
        for j in range(1, m + 1):  # left-gap recurrence is sequential
            row[j] = min(row[j], row[j - 1] + 1)
    pairs, i, j = {}, n, m
    while i and j:
        if cost[i, j] == cost[i - 1, j - 1] + pair[i - 1, j - 1]:
            if rp[i - 1] == tp[j - 1]:
                pairs[i - 1] = j - 1
            i, j = i - 1, j - 1
        elif cost[i, j] == cost[i - 1, j] + 1:
            i -= 1
        else:
            j -= 1
    return pairs


def score(ref: Track, take: Track, mode: str = "jam_sync", instrument: str = "midi",
          loop: tuple[float, float] | None = None, tolerance_ms: float | None = None,
          end_sec: float | None = None, start_sec: float = 0.0) -> dict:
    """end_sec: continuous song time when the jam stopped; reference notes before it are
    expected. Without it, the take's last note marks the end (a player who stops early in a
    phrase isn't charged for the rest). start_sec: where it began, if inside the region: the
    notes before it aren't expected."""
    if mode not in ("jam_sync", "dtw_practice") or instrument not in TOLERANCE_MS:
        raise ValueError(f"unknown mode {mode!r} or instrument {instrument!r}")
    tol = tolerance_ms or TOLERANCE_MS[instrument]
    audio = instrument != "midi"  # pitch was tracked from sound: intonation counts
    take_notes = sorted(take.notes, key=lambda n: n.start_sec)
    take_end = end_sec if end_sec is not None else \
        max((n.start_sec + n.duration_sec for n in take_notes), default=0.0) + tol / 1000
    if mode == "dtw_practice":
        loop, take_end, start_sec = None, math.inf, 0.0  # self-paced: the whole reference, no timeline
    ref_notes = [n for n in _expand(ref, loop, take_end) if n.start_sec >= start_sec]

    tempo_ratio = None
    if mode == "jam_sync":
        r, t = (Track.model_validate({**x.model_dump(), "notes": [n.model_dump() for n in ns]}, strict=False)
                for x, ns in ((ref, ref_notes), (take, take_notes)))
        pairs = _match(r, t, tol / 1000, 0.0)
        timing = {i: (take_notes[j].start_sec - ref_notes[i].start_sec) * 1000 for i, j in pairs.items()}
    else:
        pairs = _align(ref_notes, take_notes)
        timing = {}
        if len(pairs) >= 2:
            x = np.array([ref_notes[i].start_sec for i in pairs])
            y = np.array([take_notes[j].start_sec for j in pairs.values()])
            if np.ptp(x) and np.ptp(y):  # y rises with x: pairs are in order
                a, b = np.polyfit(x, y, 1)
                tempo_ratio = float(1 / a)
            else:  # all at one moment, as in a single chord: no tempo to tell
                a, b = 1.0, np.mean(y) - np.mean(x)
            # Residual in reference time: how far off the beat at the take's own tempo.
            timing = {i: float((take_notes[j].start_sec - (a * ref_notes[i].start_sec + b)) / a * 1000)
                      for i, j in pairs.items()}
        else:
            timing = {i: 0.0 for i in pairs}

    scored_velocity = ref.provenance in ("live_capture", "human_verified")
    notes, timings, cents_steady, cents_bent, t_scores, i_scores, v_scores = [], [], [], [], [], [], []
    for i, r in enumerate(ref_notes):
        e = {"ref_note_id": r.note_id, "pitch_midi": r.pitch_midi, "ref_start_sec": r.start_sec}
        if (j := pairs.get(i)) is None:
            notes.append(e | {"status": "missed"})
            continue
        t = take_notes[j]
        dt = timing[i]
        timings.append(dt)
        t_scores.append(max(0.0, 1 - abs(dt) / tol))
        e |= {"status": "matched", "take_note_id": t.note_id, "timing_offset_ms": dt, "take_confidence": t.confidence}
        if audio:
            meta_r, meta_t = r.instrument_meta, t.instrument_meta
            bent = bool((meta_r and meta_r.bend_semitones) or (meta_t and meta_t.bend_semitones))
            c = t.cents_offset  # same MIDI pitch, so the take's offset from it is the error
            (cents_bent if bent else cents_steady).append(c)
            thr = CENTS_PASS["bent" if bent else "steady"]
            i_scores.append(float(np.clip(2 - abs(c) / thr, 0, 1)))  # full marks within the threshold, 0 at twice it
            e |= {"cents_error": c, "bent": bent}
        if scored_velocity and r.velocity is not None and t.velocity is not None:
            v_scores.append(max(0.0, 1 - abs(t.velocity - r.velocity) / 64))
            e["velocity_error"] = t.velocity - r.velocity
        notes.append(e)

    matched_take = set(pairs.values())
    extra = [{"take_note_id": t.note_id, "pitch_midi": t.pitch_midi, "start_sec": t.start_sec}
             for j, t in enumerate(take_notes) if j not in matched_take]
    m, nr, nt = len(pairs), len(ref_notes), len(take_notes)
    precision, recall = (m / nt if nt else 0.0), (m / nr if nr else 0.0)
    f1 = 2 * precision * recall / (precision + recall) if precision + recall else 0.0
    timing_score = float(np.mean(t_scores)) if t_scores else 0.0
    rms = lambda v: float(np.sqrt(np.mean(np.square(v)))) if v else None  # noqa: E731
    intonation = None
    if audio:
        intonation = {"steady_rms_cents": rms(cents_steady), "bent_rms_cents": rms(cents_bent),
                      "steady_pass": rms(cents_steady) is None or rms(cents_steady) <= CENTS_PASS["steady"],
                      "bent_pass": rms(cents_bent) is None or rms(cents_bent) <= CENTS_PASS["bent"],
                      "score": float(np.mean(i_scores)) if i_scores else 0.0}
        composite = 100 * (0.4 * f1 + 0.3 * timing_score + 0.3 * intonation["score"])
    else:
        tv = timing_score if not v_scores else 0.5 * timing_score + 0.5 * float(np.mean(v_scores))
        composite = 100 * (0.5 * f1 + 0.5 * tv)

    return {
        "mode": mode, "instrument": instrument, "tolerance_ms": tol, "loop": list(loop) if loop else None,
        "reference": {"track_id": ref.track_id, "provenance": ref.provenance, "algorithm": ref.algorithm},
        "take": {"track_id": take.track_id, "provenance": take.provenance, "algorithm": take.algorithm},
        "summary": {
            "reference_notes": nr, "take_notes": nt, "matched": m, "missed": nr - m, "extra": len(extra),
            "precision": precision, "recall": recall, "note_accuracy": f1,
            # signed: positive = late (dragging), negative = early (rushing)
            "timing_ms": _stats(timings), "timing_score": timing_score, "tempo_ratio": tempo_ratio,
            "velocity_scored": bool(v_scores), "intonation": intonation, "composite_score": composite,
        },
        "notes": notes,
        "extra_notes": extra,
    }
