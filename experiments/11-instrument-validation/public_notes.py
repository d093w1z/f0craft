"""P6 on public recordings of real players (experiments/datasets.py): sung and guitar melodies.

    python experiments/11-instrument-validation/public_notes.py

  voice   vocadito. Pitch is compared with the curve its makers checked by hand. "Steady" is where
          that curve stays within 30 cents for 0.1 s: the gate's steady notes.
  guitar  GuitarSet's solos. The note being played is the latest one still sounding on any string.
          Strings ring into each other here far more than in the gate's clean takes.

The take the engine would make is scored against the notes marked by hand. For voice, the second
person's notes are scored against the first's the same way: the most that can be asked for.
"""

from __future__ import annotations

import json
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np

sys.path[:0] = [str(Path(__file__).resolve().parent), str(Path(__file__).resolve().parents[1])]
from datasets import ROOT as DATA, have  # noqa: E402
from pitch_recordings import STEADY_CENTS, Track, analyze, reference, score  # noqa: E402

Notes = list[tuple[float, float, float]]  # pitch, start, end


def midi(hz: np.ndarray) -> np.ndarray:
    return np.where(hz > 0, 69 + 12 * np.log2(np.maximum(hz, 1) / 440), np.nan)


def take_score(notes: Notes, take: Track) -> float:
    ref = reference({"instrument": take.instrument, "cues": [(round(n), a, b) for n, a, b in notes]})
    return score(ref, take, mode="dtw_practice", instrument="audio")["summary"]["composite_score"]


def heard(wav: Path, kind: str) -> tuple[np.ndarray, np.ndarray, np.ndarray, Track]:
    r = analyze(wav, kind)
    return (np.array(r["t"]), np.array([np.nan if m is None else m for m in r["midi"]]), np.array(r["loud"]),
            Track.model_validate(r["take"], strict=False))


def voice_clip(wav: Path) -> dict:
    t, m, loud, take = heard(wav, "voice")
    curve = np.loadtxt(DATA / f"vocadito/Annotations/F0/{wav.stem}_f0.csv", delimiter=",")
    ref = midi(curve[:, 1])
    around = np.lib.stride_tricks.sliding_window_view(np.pad(ref, 9, constant_values=np.nan), 19)  # 19 * 5.8 ms
    at = np.clip(np.searchsorted(curve[:, 0], t), 0, len(ref) - 1)
    steady = (np.ptp(around, axis=1) < 0.3)[at] & loud
    off = np.abs(m - ref[at])
    marked = [[(float(midi(np.array(hz))), a, a + d) for a, hz, d in
               np.loadtxt(DATA / f"vocadito/Annotations/Notes/{wav.stem}_notesA{who}.csv", delimiter=",")] for who in (1, 2)]
    return {"steady": steady.sum(), "good": (off[steady] <= STEADY_CENTS / 100).sum(), "pitched": (~np.isnan(off)).sum(),
            "octave": (off >= 6).sum(), "score": take_score(marked[0], take),
            "person": take_score(marked[0], reference({"instrument": "voice", "cues": [(round(n), a, b) for n, a, b in marked[1]]}))}


def guitar_solo(jams: Path) -> dict:
    t, m, loud, take = heard(DATA / f"guitarset/audio/{jams.stem}_mic.wav", "guitar")
    notes = sorted((n["time"], n["time"] + n["duration"], n["value"]) for k in json.loads(jams.read_text())["annotations"]
                   if k["namespace"] == "note_midi" for n in k["data"])
    ref, sounding = np.full(len(t), np.nan), np.zeros(len(t), bool)
    for a, b, n in notes:
        ref[(t >= a + 0.04) & (t < b)] = n
    off = np.where(loud, np.abs(m - ref), np.nan)
    for a, b, n in notes:  # an older note still ringing is not an octave error
        sounding |= (t >= a) & (t < b + 0.1) & (np.abs(m - n) <= 0.6)
    starts, used, hits = [(n.start_sec, n.pitch_midi) for n in take.notes], set(), 0
    for a, _, n in notes:
        near = [(abs(s - a), i) for i, (s, p) in enumerate(starts) if i not in used and abs(s - a) <= 0.07 and abs(p - n) <= 0.6]
        if near:
            used.add(min(near)[1])
            hits += 1
    return {"pitched": (~np.isnan(off)).sum(), "octave": ((off >= 6) & ~sounding).sum(), "notes": len(notes), "made": len(starts), "hits": hits,
            "score": take_score([(n, a, b) for a, b, n in notes], take)}


def score_all() -> dict[str, dict[str, float]]:
    jobs = {"voice": (voice_clip, (DATA / "vocadito/Audio").glob("*.wav")),
            "guitar": (guitar_solo, (DATA / "guitarset/annotation").glob("*_solo.jams"))}
    res = {}
    for inst, (one, files) in jobs.items():
        with ThreadPoolExecutor() as pool:
            rows = list(pool.map(one, sorted(files)))
        total = {k: float(sum(r[k] for r in rows)) for k in rows[0]}
        r = res[inst] = {"octave": total["octave"] / total["pitched"], "score": total["score"] / len(rows)}
        if inst == "voice":
            r |= {"steady": total["good"] / total["steady"], "person": total["person"] / len(rows)}
        else:
            r |= {"f1": 2 * total["hits"] / (total["notes"] + total["made"])}
        print(f"{inst}, {len(rows)} recordings:", ", ".join(f"{k} {v:.1f}" if k in ("score", "person") else f"{k} {v:.1%}" for k, v in r.items()))
    return res


if __name__ == "__main__":
    if not (have("vocadito") and have("guitarset")):
        sys.exit("run experiments/datasets.py first")
    score_all()
