"""Scoring a chord take (instrument "chords") against a song's chord lane, on the song's timeline.

Each chord of the lane is judged by the share of its length during which the take sounded the
same triad; a chord held right for half of it counts as played. Sevenths and other additions are
reported (`exact`) and not marked down: lead sheets and players leave them out, and the mic hears
them least surely. Changes are timed where the take moves to the new chord.

The result has the shape of scorer.score, so sessions, history and the report view take either:
"notes" are the lane's chords. Composite (0-100): 70 % share of the time on the right chord,
30 % timing of the changes.
"""

from __future__ import annotations

import math

from core.schema.umds import Chord, Track
from core.scoring.midi_evaluator import _stats

TOLERANCE_MS = 250.0
PLAYED = 0.5  # share of a chord's length that counts as having played it
PCS = {"C": 0, "D": 2, "E": 4, "F": 5, "G": 7, "A": 9, "B": 11}


def triad(c: Chord) -> tuple[int, str]:
    """(root pitch class, maj | min | dim | aug | sus2 | sus4 | 5)."""
    root = (PCS[c.root[0]] + {"#": 1, "b": -1}.get(c.root[1:], 0)) % 12
    q = c.quality
    if q.startswith(("dim", "min7b5", "half-dim")):
        return root, "dim"
    if q.startswith("min") or (q.startswith("m") and not q.startswith("maj")):
        return root, "min"
    for k in ("aug", "sus2", "sus4"):
        if k in q:
            return root, k
    return root, "5" if q == "5" else "maj"


SHAPES = {"maj": (0, 4, 7), "min": (0, 3, 7), "dim": (0, 3, 6), "aug": (0, 4, 8), "sus2": (0, 2, 7), "sus4": (0, 5, 7), "5": (0, 7)}


def same_triad(ref: Chord, take: Chord) -> bool:
    (r, q), (tr, tq) = triad(ref), triad(take)
    if q == "5":  # a power chord leaves the third open: any third over the root is right
        return r == tr and tq in ("5", "maj", "min")
    # D sus2 is A sus4, C aug is E aug: one set of notes, one right answer.
    return {(r + k) % 12 for k in SHAPES[q]} == {(tr + k) % 12 for k in SHAPES[tq]}


def _expected(ref: list[Chord], loop: tuple[float, float] | None, end: float) -> list[tuple[str, Chord, float, float]]:
    """(id, chord, start, end) of the chords the take could have played, repeated per pass."""
    ref = sorted(ref, key=lambda c: c.start_sec)
    if not loop:
        return [(c.chord_id, c, c.start_sec, min(c.end_sec, end)) for c in ref if c.start_sec < end]
    ls, le = loop
    out = []
    for k in range(max(1, math.ceil((end - ls) / (le - ls)))):
        shift = k * (le - ls)
        for c in ref:
            a, b = max(c.start_sec, ls) + shift, min(min(c.end_sec, le) + shift, end)
            if b > a:
                out.append((f"{c.chord_id}#{k + 1}", c, a, b))
    return out


def score_chords(ref: Track, take: Track, loop: tuple[float, float] | None = None, end_sec: float | None = None,
                 tolerance_ms: float | None = None, start_sec: float = 0.0) -> dict:
    """ref: the track holding the song's chords. start_sec and end_sec as in scorer.score."""
    if not ref.chords:
        raise ValueError("this song has no chords to compare with: add them in the chord lane")
    tol = tolerance_ms or TOLERANCE_MS
    played = sorted(take.chords, key=lambda c: c.start_sec)
    end = end_sec if end_sec is not None else max((c.end_sec for c in played), default=0.0)
    expected = [e for e in _expected(ref.chords, loop, end) if e[3] - e[2] > 0.1 and e[2] >= start_sec]  # not one cut off by Stop

    notes, timings, right, exact, total, used = [], [], 0.0, 0, 0.0, set()
    before: Chord | None = None
    for cid, c, a, b in expected:
        good, by_take = 0.0, {}
        for j, t in enumerate(played):
            if (overlap := min(b, t.end_sec) - max(a, t.start_sec)) <= 0:
                continue
            by_take[j] = overlap
            if same_triad(c, t):
                good += overlap
                used.add(j)
        share = min(1.0, good / (b - a))
        right += good
        total += b - a
        e = {"ref_note_id": cid, "symbol": c.symbol, "ref_start_sec": a, "ref_end_sec": b, "share": share}
        longest = played[max(by_take, key=by_take.get)] if by_take else None
        if longest:
            e["heard"] = longest.symbol
        if share < PLAYED:
            notes.append(e | {"status": "missed"})
        else:
            hits = [played[j] for j in by_take if same_triad(c, played[j])]
            first = min(hits, key=lambda t: abs(t.start_sec - a))
            best = max(hits, key=lambda t: min(b, t.end_sec) - max(a, t.start_sec))
            e |= {"status": "matched", "take_note_id": best.chord_id, "take_confidence": best.confidence,
                  "exact": (triad(c)[0], c.quality) == (triad(best)[0], best.quality)}
            exact += e["exact"]
            # A chord carried over from the one before has no change to time, nor has the first
            # if it was sounding when the song began.
            if not (before and same_triad(before, c)) and first.start_sec > (loop[0] if loop else 0.0) + 1e-6:
                e["timing_offset_ms"] = dt = (first.start_sec - a) * 1000
                timings.append(dt)
            notes.append(e)
        before = c

    extra = [{"take_note_id": t.chord_id, "symbol": t.symbol, "start_sec": t.start_sec}
             for j, t in enumerate(played) if j not in used and t.start_sec < end]
    m, nr = sum(n["status"] == "matched" for n in notes), len(notes)
    accuracy = right / total if total else 0.0
    timing = sum(max(0.0, 1 - abs(t) / tol) for t in timings) / len(timings) if timings else (1.0 if m else 0.0)
    return {
        "mode": "jam_sync", "instrument": "chords", "tolerance_ms": tol, "loop": list(loop) if loop else None,
        "reference": {"track_id": ref.track_id, "provenance": ref.provenance, "algorithm": ref.algorithm},
        "take": {"track_id": take.track_id, "provenance": take.provenance, "algorithm": take.algorithm},
        "summary": {
            "reference_notes": nr, "take_notes": len(played), "matched": m, "missed": nr - m, "extra": len(extra),
            "precision": m / (m + len(extra)) if m + len(extra) else 0.0, "recall": m / nr if nr else 0.0,
            "note_accuracy": accuracy, "exact": exact, "timing_ms": _stats(timings), "timing_score": timing,
            "tempo_ratio": None, "velocity_scored": False, "intonation": None,
            "composite_score": 100 * (0.7 * accuracy + 0.3 * timing * accuracy),
        },
        "notes": notes,
        "extra_notes": extra,
    }
