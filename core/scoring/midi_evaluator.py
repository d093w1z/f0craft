"""Strict-timeline MIDI take evaluator (spec §3.4, Jam Along mode).

Compares a captured UMDS `user_take` track with a reference track: per-note
match status, missed/extra notes, signed timing offset (positive = late),
duration error and velocity error.

    python -m core.scoring.midi_evaluator reference.f0c take.f0c [--tolerance-ms 75] [--offset-ms 0]
"""

from __future__ import annotations

import argparse
import json
import statistics
import sys
from collections import defaultdict

from core.schema.umds import Track, UMDSDocument, load

DEFAULT_TOLERANCE_MS = 75.0  # §3.4 default for MIDI


def _match(ref: Track, take: Track, tol_s: float, offset_s: float) -> dict[int, int]:
    """Same pitch and |onset delta| <= tolerance; closest pairs are assigned first."""
    by_pitch = defaultdict(list)
    for j, n in enumerate(take.notes):
        by_pitch[n.pitch_midi].append(j)
    # ponytail: all same-pitch pairs per key, O(n*m) per pitch; bisect windows if takes reach ~1e5 notes.
    candidates = sorted(
        (abs(dt), i, j)
        for i, r in enumerate(ref.notes)
        for j in by_pitch[r.pitch_midi]
        if abs(dt := take.notes[j].start_sec - offset_s - r.start_sec) <= tol_s
    )
    pairs, used = {}, set()
    for _, i, j in candidates:
        if i not in pairs and j not in used:
            pairs[i] = j
            used.add(j)
    return pairs


def _stats(values: list[float]) -> dict:
    if not values:
        return {"mean": None, "std": None, "mean_abs": None, "max_abs": None}
    return {
        "mean": statistics.fmean(values),
        "std": statistics.pstdev(values),
        "mean_abs": statistics.fmean(abs(v) for v in values),
        "max_abs": max(abs(v) for v in values),
    }


def evaluate(ref: Track, take: Track, tolerance_ms: float = DEFAULT_TOLERANCE_MS, offset_ms: float = 0.0) -> dict:
    offset_s = offset_ms / 1000.0
    pairs = _match(ref, take, tolerance_ms / 1000.0, offset_s)

    notes, timing, duration, velocity = [], [], [], []
    for i, r in enumerate(ref.notes):
        entry = {"ref_note_id": r.note_id, "pitch_midi": r.pitch_midi, "ref_start_sec": r.start_sec}
        if (j := pairs.get(i)) is None:
            notes.append(entry | {"status": "missed"})
            continue
        t = take.notes[j]
        dt = (t.start_sec - offset_s - r.start_sec) * 1000.0
        dd = (t.duration_sec - r.duration_sec) * 1000.0
        dv = None if t.velocity is None or r.velocity is None else t.velocity - r.velocity
        timing.append(dt)
        duration.append(dd)
        if dv is not None:
            velocity.append(float(dv))
        notes.append(entry | {
            "status": "matched",
            "take_note_id": t.note_id,
            "timing_offset_ms": dt,
            "duration_error_ms": dd,
            "velocity_error": dv,
            "take_confidence": t.confidence,
            "take_source": t.source,
        })

    matched_take = set(pairs.values())
    extra = [
        {"take_note_id": t.note_id, "pitch_midi": t.pitch_midi, "start_sec": t.start_sec, "confidence": t.confidence}
        for j, t in enumerate(take.notes)
        if j not in matched_take
    ]
    m, nr, nt = len(pairs), len(ref.notes), len(take.notes)
    precision = m / nt if nt else 0.0
    recall = m / nr if nr else 0.0
    return {
        "mode": "strict_timeline",
        "tolerance_ms": tolerance_ms,
        "offset_ms": offset_ms,
        "reference": {"track_id": ref.track_id, "provenance": ref.provenance, "algorithm": ref.algorithm},
        "take": {"track_id": take.track_id, "provenance": take.provenance, "algorithm": take.algorithm},
        "summary": {
            "reference_notes": nr,
            "take_notes": nt,
            "matched": m,
            "missed": nr - m,
            "extra": len(extra),
            "note_accuracy": recall,
            "precision": precision,
            "recall": recall,
            "f1": 2 * precision * recall / (precision + recall) if precision + recall else 0.0,
            "timing_ms": _stats(timing),
            "duration_error_ms": _stats(duration),
            "velocity_error": _stats(velocity),
        },
        "notes": notes,
        "extra_notes": extra,
    }


def _pick(doc: UMDSDocument, track_id: str | None, user_take: bool) -> Track:
    if track_id:
        return doc.track(track_id)
    return next(t for t in doc.tracks if (t.role == "user_take") == user_take)


def main(argv=None) -> int:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("reference")
    p.add_argument("take")
    p.add_argument("--ref-track")
    p.add_argument("--take-track")
    p.add_argument("--tolerance-ms", type=float, default=DEFAULT_TOLERANCE_MS)
    p.add_argument("--offset-ms", type=float, default=0.0, help="calibrated input latency to subtract from the take")
    a = p.parse_args(argv)
    report = evaluate(
        _pick(load(a.reference), a.ref_track, user_take=False),
        _pick(load(a.take), a.take_track, user_take=True),
        a.tolerance_ms,
        a.offset_ms,
    )
    json.dump(report, sys.stdout, indent=2)
    print()
    return 0


if __name__ == "__main__":
    sys.exit(main())
