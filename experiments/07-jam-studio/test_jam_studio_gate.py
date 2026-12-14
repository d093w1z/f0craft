"""Phase 7 exit gate (spec §9, P7): jamming at 0.5x-1.25x, pitch kept, on the song's timeline.

1. Stretched backing keeps pitch within ±5 cents and length within ±1% (core.stretch, on a
   tone, and here on the tune: the take's notes keep their pitches at every rate).
2. Takes at any rate land in song time within ±5 ms: the same harmonica tune is jammed through
   f0craft-rt at 0.5, 0.75, 1 and 1.25 with its output looped into its mic (jam_probe delay 0),
   after calibrating on that loop. What remains of the onset offset at rate 1 is the pitch
   tracker's detection delay: a fixed time as played, so r times that in song seconds at rate r.
   Each take's median onset offset from the tune must be within 5 ms of that.
3. Scoring a slowed take uses the song's own timeline: every take, scored against the tune's
   MIDI as stored, reaches 90% note accuracy with no change to the reference.

Runs its own engine under another JACK name and port, so a live f0craft-rt can keep running.

    cmake --build build
    pytest experiments/07-jam-studio -s
"""

from __future__ import annotations

import asyncio
import json
import os
import shutil
import socket
import statistics
import subprocess
import sys
import tempfile
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / "experiments/06-practice-loop"))
import test_practice_loop_gate as p5  # noqa: E402

from core import stretch  # noqa: E402
from core.midi_file import tracks_from_midi  # noqa: E402
from core.schema.umds import Track  # noqa: E402
from core.scoring.scorer import score  # noqa: E402

RATES = (0.5, 0.75, 1.0, 1.25)
NAME = "f0craft-rt-gate7"
MAX_DRIFT_MS, MIN_NOTE_ACCURACY = 5.0, 0.9


def free_port() -> int:
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


async def jam_all(wavs: dict[float, Path], duration: float) -> dict[float, dict]:
    """Calibrate once on the graph loop, then jam each rate's WAV; return each session_take."""
    import websockets

    port = free_port()
    env = os.environ | {"F0CRAFT_RT_NAME": NAME}
    takes = {}
    with p5.proc(p5.ENGINE, "--no-connect", "--name", NAME, "--port", port, stderr=subprocess.DEVNULL):
        await asyncio.sleep(1.0)
        with p5.proc(p5.PROBE, "delay", 0, stdout=subprocess.DEVNULL, env=env):
            await asyncio.sleep(0.8)
            async with websockets.connect(f"ws://127.0.0.1:{port}/stream", max_size=None) as ws:
                await p5.command(ws, "start_calibration")
                await p5.next_msg(ws, lambda m: m["type"] == "telemetry" and m["calibration"]["state"] == "running")
                cal = (await p5.next_msg(ws, lambda m: m["type"] == "telemetry"
                                         and m["calibration"]["state"] in ("done", "failed")))["calibration"]
                assert cal["state"] == "done", cal
                await p5.command(ws, "set_instrument", kind="harmonica", key="C")
                for rate, wav in wavs.items():
                    # Plays once and stops itself: the take arrives as reason "finished".
                    await p5.command(ws, "start_jam", audio_path=str(wav), playback_rate=rate)
                    takes[rate] = await p5.next_msg(ws, lambda m: m["type"] == "session_take",
                                                    timeout=duration / rate + 10)
    return takes


def onset_offsets_ms(take: dict, notes: list[tuple[float, float, int]]) -> list[float]:
    """Song-time offset of each tune note's onset to the take note of the same pitch nearest it."""
    heard = [(n["start_sec"], n["pitch_midi"]) for n in take["notes"]]
    out = []
    for start, _, pitch in notes:
        cands = [t for t, p in heard if p == pitch and abs(t - start) < 0.25]
        if cands:
            out.append(1000 * (min(cands, key=lambda t: abs(t - start)) - start))
    return out


def measure() -> dict:
    res: dict = {}
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        wav, midi, notes = p5.make_song(tmp)
        duration = notes[-1][1] + p5.TAIL_SEC
        (ref,), _ = tracks_from_midi(midi)
        wavs = {}
        for rate in RATES:
            if rate == 1.0:
                wavs[rate] = wav
            else:
                wavs[rate] = tmp / f"tune_{rate}.wav"
                stretch.stretch(wav, wavs[rate], rate)
        takes = asyncio.run(jam_all(wavs, duration))
        for rate, t in takes.items():
            audio = t["takes"].get("audio") or {"notes": []}
            offs = onset_offsets_ms(audio, notes)
            r = {"reason": t["reason"], "playback_rate": t["jam"]["playback_rate"], "end_sec": t["jam"]["end_sec"],
                 "found": len(offs), "of": len(notes), "median_onset_ms": statistics.median(offs) if offs else None}
            if audio["notes"]:
                rep = score(ref, Track.model_validate(audio), mode="jam_sync", instrument="harmonica",
                            end_sec=t["jam"]["end_sec"])
                r["note_accuracy"] = rep["summary"]["note_accuracy"]
            res[rate] = r
    return res


def gate(res: dict) -> list[str]:
    f = []
    base = res[1.0]["median_onset_ms"]
    for rate, r in res.items():
        if r["playback_rate"] != rate:
            f.append(f"{rate}x: engine reported playback_rate {r['playback_rate']}")
        if r["found"] < r["of"]:
            f.append(f"{rate}x: {r['found']} of {r['of']} notes heard at their pitch and time")
        if base is None or r["median_onset_ms"] is None or abs(r["median_onset_ms"] - rate * base) > MAX_DRIFT_MS:
            f.append(f"{rate}x: onset {r['median_onset_ms']} ms, expected {rate} x {base} ms (limit ±{MAX_DRIFT_MS})")
        if r.get("note_accuracy", 0) < MIN_NOTE_ACCURACY:
            f.append(f"{rate}x: note accuracy {r.get('note_accuracy')} < {MIN_NOTE_ACCURACY}")
    return f


def _missing() -> str | None:
    if not p5.ENGINE.exists() or not p5.PROBE.exists():
        return "build f0craft-rt and jam_probe first (cmake --build build)"
    if not shutil.which("pw-jack") or subprocess.run(["pw-jack", "true"], capture_output=True).returncode:
        return "needs PipeWire with pipewire-jack"
    if not shutil.which("rubberband") or not shutil.which("ffmpeg"):
        return "needs the rubberband and ffmpeg command-line tools"
    return None


def test_phase7_gate():
    if reason := _missing():
        pytest.skip(reason)
    res = measure()
    print(json.dumps(res, indent=1))
    assert not gate(res), gate(res)


if __name__ == "__main__":
    if reason := _missing():
        sys.exit(reason)
    res = measure()
    print(json.dumps(res, indent=1))
    fails = gate(res)
    print("\nP7 GATE:", "PASS" if not fails else "FAIL\n  " + "\n  ".join(fails))
    sys.exit(1 if fails else 0)
