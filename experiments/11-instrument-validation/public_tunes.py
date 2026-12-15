"""P6's clean tune, on public recordings of people singing a known melody (experiments/datasets.py).

    python experiments/11-instrument-validation/public_tunes.py

The take the engine would make is scored in self-paced mode, as the gate does:
  row   VocalSet's "Row, Row, Row Your Boat": against the notes written, timed as they were sung.
        The notes as sung, marked by hand, are scored against the same. Where those get 90 the
        singer gave a clean take, and whatever the engine's take lacks is the engine's doing.
  csd   children's songs against their scores, which fit the singing in time. There is no separate
        marking of what was sung, so every take counts as clean.
"""

from __future__ import annotations

import csv
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np

sys.path[:0] = [str(Path(__file__).resolve().parent), str(Path(__file__).resolve().parents[1])]
from datasets import ROOT as DATA, have  # noqa: E402
from pitch_recordings import MIN_SCORE, Track, analyze, score  # noqa: E402

Notes = list[tuple[float, float, float]]  # pitch, start, end


def track(notes: Notes) -> Track:
    return Track.model_validate({"track_id": "tune", "role": "melody", "instrument": "voice", "provenance": "human_verified", "notes": [
        {"note_id": f"n_{i:04}", "pitch_midi": round(p), "cents_offset": 100 * (p - round(p)), "start_sec": a, "duration_sec": b - a,
         "confidence": 1.0, "source": "by hand"} for i, (p, a, b) in enumerate(notes, 1)]}, strict=False)


def points(ref: Track, take: Track) -> float:
    return score(ref, take, mode="dtw_practice", instrument="audio")["summary"]["composite_score"]


def compare(wav: Path, written: Notes, sung: Notes) -> tuple[str, float, float, float, float]:
    """Name, the singer's score, the engine's, and per note sung: notes made, and notes started
    (within 0.1 s, same pitch)."""
    take = Track.model_validate(analyze(wav, "voice")["take"], strict=False)
    starts = [(n.start_sec, n.pitch_midi) for n in take.notes]
    found = sum(any(abs(s - a) < 0.1 and q == round(p) for s, q in starts) for p, a, _ in sung)
    return wav.stem, points(track(written), track(sung)), points(track(written), take), len(starts) / len(sung), found / len(sung)


def row(marks: Path) -> tuple | None:
    wav = next((DATA / "vocalset/VocalSet/FULL").glob(f"*/excerpts/straight/{marks.stem}.wav"), None)
    if not wav:
        return None  # one singer's is marked but not in the archive
    with marks.open() as f:
        rows = [{k.strip(): v for k, v in r.items() if k} for r in csv.DictReader(f)]
    rows = [r for r in rows if r["Type"] == "Sound" and float(r["Ground Truth MIDI code"] or 0) > 0]
    at = [(float(r["Start time"]), float(r["Start time"]) + float(r["Duration"])) for r in rows]
    return compare(wav, [(float(r["Ground Truth MIDI code"]), *t) for r, t in zip(rows, at)],
                   [(float(r["Estimated MIDI code"]), *t) for r, t in zip(rows, at)])


def song(marks: Path) -> tuple:
    with marks.open() as f:
        notes = [(float(r["pitch"]), float(r["start"]), float(r["end"])) for r in csv.DictReader(f)]
    return compare(DATA / f"csd/CSD/english/wav/{marks.stem}.wav", notes, notes)


def score_all() -> dict[str, list[tuple]]:
    res = {}
    for name, one, files in (("row", row, "vocalset/VocalSet/annotations/extended 1/without file header/straight/*.csv"), ("csd", song, "csd/CSD/english/csv/*.csv")):
        with ThreadPoolExecutor() as pool:
            got = [r for r in pool.map(one, sorted(DATA.glob(files))) if r]
        clean = res[name] = [r for r in got if r[1] >= MIN_SCORE]
        mean = np.mean([r[1:] for r in clean], axis=0)
        print(f"{name}: {len(clean)} clean takes of {len(got)}; the engine's score {mean[1]:.0f} on average, best {max(r[2] for r in clean):.0f}; "
              f"it makes {mean[2]:.2f} notes for each one sung and starts {mean[3]:.0%} of them")
    return res


if __name__ == "__main__":
    if not (have("vocalset") and have("csd")):
        sys.exit("run experiments/datasets.py first")
    score_all()
