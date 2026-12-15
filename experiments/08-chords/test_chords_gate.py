"""P8 gate: chords from the mic.

- test_sampled_instruments: the recogniser on sampled guitars and pianos (synth.py), from the sound
  font its constants were set on and from one they weren't: >= 80 % of chords per instrument.
- test_take_through_the_engine: a chord song played through the live engine's graph loop comes back
  as a take that scores against the song's chord lane.
- test_public_recordings: the spec's exit criterion, >= 80 % on strummed and held chords, on real
  players recorded by others. Skipped, not passed, until experiments/datasets.py has fetched them.
- test_own_recordings: the same on takes made with experiments/record.py, if there are any.
"""

import asyncio
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path[:0] = [str(ROOT), str(HERE), str(ROOT / "experiments/06-practice-loop")]

import synth  # noqa: E402
import test_practice_loop_gate as p5  # noqa: E402
from core.schema.umds import Track  # noqa: E402
from core.scoring.chord_scorer import score_chords  # noqa: E402
from evaluate import ANALYZE, evaluate, false_chords  # noqa: E402
from chord_recordings import FOLDER, score_all  # noqa: E402
from public_chords import HELD, have, score_all as public_chords  # noqa: E402

MIN_ACCURACY = 0.80
NAME, PORT = "f0craft-rt-gate8", 9018
QUALITY = {"": "maj", "m": "min", "m7": "min7"}

needs_synth = pytest.mark.skipif(not ANALYZE.exists() or not shutil.which("fluidsynth") or not synth.FONTS["tune"].exists(),
                                 reason="needs the build, fluidsynth and the FluidR3 sound font")


@needs_synth
@pytest.mark.parametrize("font", ["tune", "held_out"])
def test_sampled_instruments(font, tmp_path):
    if not synth.FONTS[font]:
        pytest.skip("the second sound font comes with .venv-ml")
    bad = []
    for name, wav, truth in synth.dataset(font, tmp_path):
        r = evaluate(wav, truth)
        print(f"{font:9} {name:24} triad {r['triad']:.0%} exact {r['exact']:.0%} of {r['n']}; live {r['live_ms']:.0f} ms")
        if r["triad"] < MIN_ACCURACY or r["live_ms"] > 400:
            bad.append((name, r["triad"], r["live_ms"]))
    heard = {name: false_chords(wav) for name, wav in synth.not_chords(font, tmp_path)}
    print(f"{font:9} called a chord:", {k: f"{v:.0%}" for k, v in heard.items()})
    assert not bad and heard["noise"] == 0 and max(heard.values()) < 0.5, (bad, heard)


def chord_track(truth) -> Track:
    out = []
    for i, (s, a, b) in enumerate(truth):
        root, q = synth.split(s)
        out.append({"chord_id": f"c{i + 1}", "symbol": s, "root": synth.NAMES[root], "quality": QUALITY.get(q, q),
                    "start_sec": a, "end_sec": b, "confidence": 1.0, "source": "truth"})
    return Track.model_validate({"track_id": "song", "role": "chords", "instrument": "score", "provenance": "human_verified",
                                 "chords": out}, strict=False)


async def jam(wav: Path) -> dict:
    import websockets

    with p5.proc(p5.ENGINE, "--no-connect", "--name", NAME, "--port", PORT, stderr=subprocess.DEVNULL):
        await asyncio.sleep(1.0)
        with p5.proc(p5.PROBE, "delay", 0, stdout=subprocess.DEVNULL, env=os.environ | {"F0CRAFT_RT_NAME": NAME}):
            await asyncio.sleep(0.8)
            async with websockets.connect(f"ws://127.0.0.1:{PORT}/stream", max_size=None) as ws:
                await p5.command(ws, "start_calibration")
                await p5.next_msg(ws, lambda m: m["type"] == "telemetry" and m["calibration"]["state"] == "running")
                await p5.next_msg(ws, lambda m: m["type"] == "telemetry" and m["calibration"]["state"] in ("done", "failed"))
                await p5.command(ws, "set_instrument", kind="chords")
                await p5.command(ws, "start_jam", audio_path=str(wav))
                live = await p5.next_msg(ws, lambda m: m["type"] == "telemetry" and (m["song_time_sec"] or 0) > 1.5)
                take = await p5.next_msg(ws, lambda m: m["type"] == "session_take", timeout=60)
                return take | {"live": live["chord"]}


@needs_synth
def test_take_through_the_engine():
    if not p5.ENGINE.exists() or not p5.PROBE.exists() or not shutil.which("pw-jack") \
            or subprocess.run(["pw-jack", "true"], capture_output=True).returncode:
        pytest.skip("needs the engine build and PipeWire with pipewire-jack")
    with tempfile.TemporaryDirectory() as d:
        wav = Path(d) / "song.wav"
        truth = synth.take("guitar", ["C", "G", "Am", "F", "C", "G7", "Em", "Dm"], synth.FONTS["tune"], wav, program=25, beat=0.5, seed=3)
        take = asyncio.run(jam(wav))
    heard = Track.model_validate(take["takes"]["audio"], strict=False)
    r = score_chords(chord_track(truth), heard, end_sec=take["jam"]["end_sec"])
    s = r["summary"]
    print("heard", [(c.symbol, round(c.start_sec, 2)) for c in heard.chords])
    print(f"score {s['composite_score']:.0f}, {s['matched']}/{s['reference_notes']} chords, right {s['note_accuracy']:.0%} of the time, "
          f"changes {s['timing_ms']['mean']:+.0f} ms")
    assert take["live"]["symbol"] == "C" and 0 < take["live"]["confidence"] <= 1
    assert not heard.notes and s["matched"] == s["reference_notes"] == 8 and s["composite_score"] >= 85
    assert abs(s["timing_ms"]["mean"]) < 60


def test_public_recordings():
    if not (have("guitarset") and have("smd-piano")):
        pytest.skip("public recordings not downloaded: run experiments/datasets.py")
    res = public_chords()
    assert all(r[HELD][0] >= MIN_ACCURACY for r in res.values()), res


def test_own_recordings():
    if not any(FOLDER.glob("*.json")):
        pytest.skip("no chord recordings yet: run experiments/record.py guitar-chords")
    res = score_all(FOLDER)
    assert all(a >= MIN_ACCURACY for a in res.values()), res
