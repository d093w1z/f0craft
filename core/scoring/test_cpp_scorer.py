"""The C++ scorer (Android) gives the same reports as the Python one."""

import json
import random
import subprocess
from pathlib import Path

import pytest

from core.schema.umds import Track
from core.scoring.chord_scorer import score_chords
from core.scoring.scorer import score

CPP = Path(__file__).parents[2] / "build/engine-rt/score_lines"


def python(job: dict) -> dict:
    ref, take = (Track.model_validate(job[k], strict=False) for k in ("ref", "take"))
    loop = tuple(job["loop"]) if job.get("loop") else None
    if job["instrument"] == "chords":
        return score_chords(ref, take, loop, job.get("end_sec"))
    return score(ref, take, job["mode"], job["instrument"], loop, end_sec=job.get("end_sec"))


def cpp(jobs: list[dict]) -> list[dict]:
    r = subprocess.run([CPP], input="\n".join(map(json.dumps, jobs)), capture_output=True, text=True, check=True)
    return [json.loads(line) for line in r.stdout.splitlines()]


def difference(a, b, at="report") -> str | None:
    if isinstance(a, dict) and isinstance(b, dict):
        if a.keys() != b.keys():
            return f"{at}: fields {sorted(a.keys() ^ b.keys())}"
        return next((d for k in a if (d := difference(a[k], b[k], f"{at}.{k}"))), None)
    if isinstance(a, list) and isinstance(b, list):
        if len(a) != len(b):
            return f"{at}: {len(a)} and {len(b)} items"
        return next((d for i, x in enumerate(a) if (d := difference(x, b[i], f"{at}[{i}]"))), None)
    number = all(isinstance(v, (int, float)) and not isinstance(v, bool) for v in (a, b))
    return None if (abs(a - b) < 1e-6 if number else a == b) else f"{at}: {a!r} and {b!r}"


def track(role: str, provenance: str, **events) -> dict:
    return {"track_id": role, "role": role, "instrument": "x", "provenance": provenance, "algorithm": None, **events}


def notes_job(r: random.Random) -> dict:
    grid = r.random() < 0.3  # exact times and few pitches: many equally good pairings
    when = (lambda t: round(t * 4) / 4) if grid else (lambda t: t)
    audio = r.random() < 0.5
    pitches = range(60, 60 + r.choice([2, 5, 12]))

    def note(i, pitch, start):
        bend = r.choice([None, 0, 1.0]) if audio else None
        return {"note_id": f"n{i}", "pitch_midi": pitch, "cents_offset": r.uniform(-50, 50) if audio else 0.0,
                "start_sec": max(0.0, start), "duration_sec": r.uniform(0.05, 0.8), "velocity": r.choice([None, r.randint(1, 127)]),
                "confidence": r.random(), "source": "t",
                "instrument_meta": {"instrument": "harmonica", "bend_semitones": bend} if r.random() < 0.5 else None}

    n = r.choice([0, 1, 2, 5, 20, 60])
    ref = [note(i, r.choice(pitches), when(i * 0.4 + r.uniform(0, 0.2))) for i in range(n)]
    speed, late, jitter = r.choice([1.0, 1.0, 0.7, 1.4]), r.uniform(-0.1, 0.5), r.choice([0.0, 0.03, 0.1])
    take = [note(i, x["pitch_midi"] if r.random() > 0.05 else r.choice(pitches), when(x["start_sec"] / speed + late + r.gauss(0, jitter)))
            for i, x in enumerate(ref) if r.random() > 0.1]
    take += [note(100 + i, r.choice(pitches), when(r.uniform(0, n * 0.4 + 1))) for i in range(r.choice([0, 0, 1, 5]))]
    r.shuffle(take)
    return {"mode": r.choice(["jam_sync", "dtw_practice"]), "instrument": "audio" if audio else "midi",
            "ref": track("melody", r.choice(["algorithmic", "live_capture"]), notes=ref), "take": track("user_take", "live_capture", notes=take),
            "loop": r.choice([None, None, [1.0, 3.0]]), "end_sec": r.choice([None, 4.0, 11.3])}


def chords_job(r: random.Random) -> dict:
    qualities = ["maj", "min", "7", "min7", "maj7", "dim", "min7b5", "aug", "sus2", "sus4", "7sus4", "5", "m6"]

    def lane(roots):
        t, out = 0.0, []
        for i in range(r.randint(1, 12)):
            end = t + r.uniform(0.05, 2.5)
            root, q = r.choice(roots), r.choice(qualities[: r.choice([2, 13])])
            if r.random() > 0.1:
                out.append({"chord_id": f"c{i}", "symbol": root + q, "root": root, "quality": q, "bass": None, "start_sec": t,
                            "end_sec": end, "confidence": r.random(), "source": "t"})
            t = end
        return out

    roots = r.choice([["C", "E", "G#"], ["D", "A", "F#", "Bb"]])
    ref = lane(roots)
    take = [c | {"start_sec": max(0.0, c["start_sec"] + r.uniform(-0.2, 0.2)), "end_sec": c["end_sec"] + 0.2} for c in ref]
    return {"mode": "jam_sync", "instrument": "chords", "ref": track("chords", "algorithmic", chords=ref),
            "take": track("user_take", "live_capture", chords=r.choice([take, lane(roots)])),
            "loop": r.choice([None, [1.0, 4.0]]), "end_sec": r.choice([None, 6.0, 13.0])}


@pytest.mark.skipif(not CPP.exists(), reason="engine not built")
def test_same_reports():
    r = random.Random(14)
    jobs = [notes_job(r) for _ in range(1500)]
    jobs += [j for j in (chords_job(r) for _ in range(700)) if j["ref"]["chords"]]
    for i, (job, got) in enumerate(zip(jobs, cpp(jobs), strict=True)):
        assert (d := difference(python(job), got)) is None, f"job {i} ({job['mode']}, {job['instrument']}): {d}"
