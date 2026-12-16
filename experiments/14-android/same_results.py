"""P14: do the phone's trackers and scorer give what the desktop's give?

Runs the desktop analysers of P6 and P8 and the C++ scorer, built for the phone, over a sample of the
same recordings, and compares the notes, chords and scores. Nothing is installed: the programs run from
the phone's temporary folder over adb, and are deleted afterwards.

    python experiments/14-android/same_results.py build/android    # on the phone connected by USB
    python experiments/14-android/same_results.py build/bundled    # here: the phone's aubio, this processor
"""

import json
import os
import random
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT), str(ROOT / "experiments")]

from core.scoring.test_cpp_scorer import chords_job, notes_job, python  # noqa: E402
from datasets import ROOT as DATA  # noqa: E402

PITCH, CHORDS, SCORE = ("experiments/11-instrument-validation/pitch_analyze", "experiments/08-chords/chord_analyze", "engine-rt/score_lines")
SAME_SEC = 0.02
MIN_SAME, MAX_SCORE_DIFF = 0.99, 0.1
PHONE = "/data/local/tmp/f0craft-p14"


def recordings() -> list[tuple[str, Path]]:
    own = [(p.name.split("_")[0], p) for p in sorted((ROOT / "test-data/instruments").glob("*.wav"))]
    out = [("guitar" if k == "guitar" else "melodic", p) for k, p in own]
    for kind, files, every in (("voice", "vocadito/Audio/*.wav", 2), ("voice", "csd/CSD/english/wav/*.wav", 10),
                               ("guitar", "guitarset/audio/*_solo_mic.wav", 12), ("chords", "guitarset/audio/*_comp_mic.wav", 12),
                               ("chords", "smd-piano/*.wav", 10)):
        out += [(kind, p) for p in sorted(DATA.glob(files))[::every]]
    return out


def command(build: str, kind: str, wav: str) -> str:
    return f"{build}/{CHORDS} {wav}" if kind == "chords" else f"{build}/{PITCH} {wav} {kind}"


def run_here(build: Path, jobs, folder: Path, score_in: Path) -> tuple[list[dict], list[dict]]:
    sh = lambda c: subprocess.run(c, shell=True, check=True, capture_output=True, text=True).stdout  # noqa: E731
    with ThreadPoolExecutor(os.cpu_count()) as pool:
        heard = list(pool.map(lambda j: json.loads(sh(command(str(build), j[0], f"{folder}/{j[1]}"))), jobs))
    return heard, [json.loads(x) for x in sh(f"{build}/{SCORE} < {score_in}").splitlines()]


def run_phone(build: Path, jobs, folder: Path, score_in: Path) -> tuple[list[dict], list[dict]]:
    adb = lambda *a: subprocess.run(["adb", *map(str, a)], check=True, capture_output=True, text=True).stdout  # noqa: E731
    out = folder / "out"
    try:
        for exe in (PITCH, CHORDS, SCORE):
            adb("shell", "mkdir", "-p", f"{PHONE}/{Path(exe).parent}")
            adb("push", build / exe, f"{PHONE}/{exe}")
        for name in {w for _, w in jobs} | {score_in.name}:
            adb("push", folder / name, f"{PHONE}/{name}")
        lines = [f"{command('.', k, w)} > {i}.json || echo FAILED {w}" for i, (k, w) in enumerate(jobs)]
        (folder / "run.sh").write_text("cd %s\n(%s) & (%s) & (%s) & (%s) & wait\n./%s < %s > scores.json\n" % (
            PHONE, *(" ; ".join(lines[i::4]) or ":" for i in range(4)), SCORE, score_in.name))
        adb("push", folder / "run.sh", f"{PHONE}/run.sh")
        if said := adb("shell", "sh", f"{PHONE}/run.sh"):
            raise SystemExit(said)
        out.mkdir()
        for name in [f"{i}.json" for i in range(len(jobs))] + ["scores.json"]:
            adb("pull", f"{PHONE}/{name}", out / name)
    finally:
        subprocess.run(["adb", "shell", "rm", "-rf", PHONE], capture_output=True)
    return [json.loads((out / f"{i}.json").read_text()) for i in range(len(jobs))], [json.loads(x) for x in (out / "scores.json").read_text().splitlines()]


def same_notes(a: list[dict], b: list[dict]) -> int:
    left, same = list(b), 0
    for n in a:
        near = [m for m in left if m["pitch_midi"] == n["pitch_midi"] and abs(m["start_sec"] - n["start_sec"]) <= SAME_SEC]
        if near:
            left.remove(min(near, key=lambda m: abs(m["start_sec"] - n["start_sec"])))
            same += 1
    return same


def same_chords(a: list[dict], b: list[dict]) -> float:
    return sum(max(0.0, min(x["end"], y["end"]) - max(x["start"], y["start"])) for x in a for y in b if x["symbol"] == y["symbol"])


def main() -> None:
    build = Path(sys.argv[1]).resolve()
    on_phone = "android" in build.name
    jobs = recordings()
    with tempfile.TemporaryDirectory(dir=ROOT / "build") as tmp:
        folder = Path(tmp)

        def convert(i: int) -> tuple[str, str]:  # the phone's WAV reader doesn't resample: give both the same file
            subprocess.run(["ffmpeg", "-v", "error", "-i", jobs[i][1], "-ac", "1", "-ar", "48000", "-sample_fmt", "s16", f"{folder}/{i}.wav"], check=True)
            return jobs[i][0], f"{i}.wav"

        with ThreadPoolExecutor(os.cpu_count()) as pool:
            wavs = list(pool.map(convert, range(len(jobs))))
        r = random.Random(14)
        scored = [notes_job(r) for _ in range(1000)] + [j for j in (chords_job(r) for _ in range(500)) if j["ref"]["chords"]]
        (folder / "jobs.jsonl").write_text("\n".join(map(json.dumps, scored)) + "\n")
        here, _ = run_here(ROOT / "build", wavs, folder, folder / "jobs.jsonl")
        there, scores = (run_phone if on_phone else run_here)(build, wavs, folder, folder / "jobs.jsonl")

    same, total = {}, {}
    for (kind, path), a, b in zip(jobs, here, there, strict=True):
        if kind == "chords":
            s, n = same_chords(a["chords"], b["chords"]), max(sum(c["end"] - c["start"] for c in x["chords"]) for x in (a, b))
        else:
            s, n = same_notes(a["take"]["notes"], b["take"]["notes"]), max(len(x["take"]["notes"]) for x in (a, b))
        same[kind], total[kind] = same.get(kind, 0) + s, total.get(kind, 0) + n
        if n and s / n < MIN_SAME:
            print(f"  {s / n:6.1%} of {n:.0f} {'s' if kind == 'chords' else 'notes'}: {path.name} ({kind})")
    for kind in same:
        print(f"{kind}: {same[kind] / total[kind]:.2%} of {total[kind]:.0f} {'seconds of chords' if kind == 'chords' else 'notes'} the same")
    off = max(abs(python(j)["summary"]["composite_score"] - s["summary"]["composite_score"]) for j, s in zip(scored, scores, strict=True))
    print(f"scores: {len(scores)} takes, at most {off:.2g} points from the Python scorer")
    assert all(same[k] / total[k] >= MIN_SAME for k in same) and off <= MAX_SCORE_DIFF


if __name__ == "__main__":
    main()
