"""Phase 4 exit gate (spec §9, P4):

- round-trip latency calibrated within ±5 ms
- end-to-end MIDI visual feedback < 30 ms
- pitch visual feedback < 100 ms

Visual latency is measured from the moment a stimulus enters the system to the moment the UI
has drawn it: jam_probe stamps each MIDI note-on (when written to the ALSA sequencer, as a USB
keyboard's driver would) and each tone onset (the wall time of the JACK period carrying its
first sample); the UI, running in headless Firefox with ?probe=1, reports the wall time right
after the animation frame that drew it. Same machine, same CLOCK_REALTIME. The 95th percentile
must meet the bound, not just the mean.

Not included: USB transfer (~1 ms), audio input hardware latency (the calibrated round trip
covers it), and display scan-out after the frame is drawn (~1 refresh).

    cmake --build build && (cd ui && npm run build)
    pytest experiments/05-jam-sync -s
    python experiments/05-jam-sync/test_jam_sync_gate.py            # report
    python experiments/05-jam-sync/test_jam_sync_gate.py --hardware # also calibrate the real speaker/mic 5x
"""

from __future__ import annotations

import asyncio
import contextlib
import functools
import http.server
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

import numpy as np
import pytest

ROOT = Path(__file__).resolve().parents[2]
ENGINE = ROOT / "build/engine-rt/f0craft-rt"
PROBE = ROOT / "build/experiments/05-jam-sync/jam_probe"
UI_DIST = ROOT / "ui/dist"
# Its own engine name and port: an f0craft-rt in use keeps 9001, and its live mic, to itself.
NAME, PORT, UI_PORT = "f0craft-rt-gate4", 9014, 8765
WS = f"ws://127.0.0.1:{PORT}/stream"
ENGINE_ARGS = ("--name", NAME, "--port", PORT)
PROBE_ENV = os.environ | {"F0CRAFT_RT_NAME": NAME}

CAL_TOL_MS, MIDI_MAX_MS, PITCH_MAX_MS = 5.0, 30.0, 100.0
DELAY = 4800  # known delay for the calibration check, samples (100 ms)


@contextlib.contextmanager
def proc(*args, **kw):
    p = subprocess.Popen([str(a) for a in args], **kw)
    try:
        yield p
    finally:
        p.terminate()
        try:
            p.wait(5)
        except subprocess.TimeoutExpired:
            p.kill()


@contextlib.contextmanager
def serve_ui():
    class Quiet(http.server.SimpleHTTPRequestHandler):
        def log_message(self, *a):
            pass

    handler = functools.partial(Quiet, directory=str(UI_DIST))
    srv = http.server.ThreadingHTTPServer(("127.0.0.1", UI_PORT), handler)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    try:
        yield f"http://127.0.0.1:{UI_PORT}/?probe=1&engine={WS}&api=http://127.0.0.1:9"  # no API: the UI would save the test's calibration
    finally:
        srv.shutdown()


async def calibrate(ws) -> dict:
    await ws.send(json.dumps({"type": "command", "action": "start_calibration", "params": {}}))
    running = False
    while True:
        m = json.loads(await ws.recv())
        if m["type"] == "telemetry":
            c = m["calibration"]
            running |= c["state"] == "running"
            if running and c["state"] in ("done", "failed"):
                return c


async def collect_acks(ws, stop: asyncio.Event, acks: list):
    while not stop.is_set():
        try:
            m = json.loads(await asyncio.wait_for(ws.recv(), 0.2))
        except asyncio.TimeoutError:
            continue
        if m["type"] == "paint_ack":
            acks.append(m["params"])


async def run_probe(*args) -> list[dict]:
    p = await asyncio.create_subprocess_exec(str(PROBE), *map(str, args), stdout=asyncio.subprocess.PIPE, env=PROBE_ENV)
    out, _ = await p.communicate()
    if p.returncode:
        raise RuntimeError(f"jam_probe {args} failed")
    return [json.loads(line) for line in out.decode().splitlines()]


def pair_midi(sent: list[dict], acks: list[dict]) -> list[float | None]:
    """Each note-on with the first paint of that note after it was sent; None if never drawn."""
    lat, pool = [], [a for a in acks if a["kind"] == "midi"]
    for s in sent:
        hit = next((a for a in pool if a["note"] == s["note"] and a["painted_epoch_ms"] >= s["sent_epoch_ms"]), None)
        if hit:
            pool.remove(hit)
        lat.append(hit["painted_epoch_ms"] - s["sent_epoch_ms"] if hit else None)
    return lat


def pair_pitch(onsets: list[dict], acks: list[dict]) -> list[float | None]:
    """Each tone with the first pitched paint after its onset (and before the next tone),
    at the right pitch; None if never drawn."""
    lat, pool = [], sorted((a for a in acks if a["kind"] == "pitch"), key=lambda a: a["painted_epoch_ms"])
    for i, o in enumerate(onsets):
        end = onsets[i + 1]["onset_epoch_ms"] if i + 1 < len(onsets) else float("inf")
        hit = next((a for a in pool if o["onset_epoch_ms"] <= a["painted_epoch_ms"] < end
                    and a["midi_float"] is not None and abs(a["midi_float"] - o["midi"]) < 0.5), None)
        lat.append(hit["painted_epoch_ms"] - o["onset_epoch_ms"] if hit else None)
    return lat


def stats(per_stimulus: list[float | None]) -> dict:
    lat = [x for x in per_stimulus if x is not None]
    a = np.array(lat) if lat else np.array([np.nan])
    return {"n": len(per_stimulus), "matched": len(lat), "mean_ms": float(np.mean(a)), "p95_ms": float(np.percentile(a, 95)),
            "max_ms": float(np.max(a)), "missed": [i for i, x in enumerate(per_stimulus) if x is None]}


async def measure(hardware: bool) -> dict:
    import websockets

    res: dict = {}
    with proc(ENGINE, "--no-connect", *ENGINE_ARGS, stderr=subprocess.DEVNULL):
        await asyncio.sleep(1.0)
        async with websockets.connect(WS) as ws:
            # Calibration against a known graph delay: the difference must be exactly DELAY.
            cal = {}
            for d in (0, DELAY):
                with proc(PROBE, "delay", d, stdout=subprocess.DEVNULL, env=PROBE_ENV):
                    await asyncio.sleep(0.8)
                    cal[d] = await calibrate(ws)
            res["calibration"] = {
                "base_samples": cal[0]["round_trip_samples"], "delayed_samples": cal[DELAY]["round_trip_samples"],
                "error_ms": (cal[DELAY]["round_trip_samples"] - cal[0]["round_trip_samples"] - DELAY) / 48.0,
                "spread_ms": max(cal[0]["spread_ms"], cal[DELAY]["spread_ms"]),
                "ok_states": [cal[0]["state"], cal[DELAY]["state"]],
            }

        with serve_ui() as url, tempfile.TemporaryDirectory() as profile, \
                proc("firefox", "--headless", "--no-remote", "--profile", profile, url,
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL):
            async with websockets.connect(WS) as ws:
                acks: list = []
                stop = asyncio.Event()
                listener = asyncio.create_task(collect_acks(ws, stop, acks))
                # The UI says "ready" when its socket opens; a cold browser start can take a while.
                for _ in range(300):
                    if any(a["kind"] == "ready" for a in acks):
                        break
                    await asyncio.sleep(0.1)
                else:
                    raise RuntimeError("the UI never connected to the engine (headless Firefox)")
                await asyncio.sleep(0.5)  # first frames drawn
                sent = await run_probe("midi", 60, 250)
                onsets = await run_probe("tone", 30, 600)
                await asyncio.sleep(0.5)
                stop.set()
                await listener
        res["midi"] = stats(pair_midi(sent, acks))
        res["pitch"] = stats(pair_pitch(onsets, acks))

    if hardware:  # real speaker -> air -> mic, five calibrations: they must agree within ±5 ms
        with proc(ENGINE, *ENGINE_ARGS, stderr=subprocess.DEVNULL):
            await asyncio.sleep(1.0)
            async with websockets.connect(WS) as ws:
                runs = [await calibrate(ws) for _ in range(5)]
        ok = [r["round_trip_ms"] for r in runs if r["state"] == "done"]
        res["hardware"] = {"runs_ms": ok, "failed": [r["error"] for r in runs if r["state"] != "done"],
                           "range_ms": (max(ok) - min(ok)) if ok else None, "reported_ms": runs[0]["reported_ms"]}
    return res


def gate(r: dict) -> list[str]:
    f = []
    c = r["calibration"]
    if c["ok_states"] != ["done", "done"] or abs(c["error_ms"]) > CAL_TOL_MS or c["spread_ms"] > 2 * CAL_TOL_MS:
        f.append(f"calibration: {c}")
    for kind, bound in (("midi", MIDI_MAX_MS), ("pitch", PITCH_MAX_MS)):
        s = r[kind]
        if s["matched"] < s["n"] or not s["p95_ms"] < bound:
            f.append(f"{kind}: {s['matched']}/{s['n']} drawn, p95 {s['p95_ms']:.1f} ms (bound {bound:.0f} ms)")
    if "hardware" in r:
        h = r["hardware"]
        if h["failed"] or h["range_ms"] is None or h["range_ms"] > 2 * CAL_TOL_MS:
            f.append(f"hardware calibration: {h}")
    return f


def print_report(r: dict) -> None:
    c = r["calibration"]
    print(f"calibration  graph loop {c['base_samples']} samples, +{DELAY} delay -> {c['delayed_samples']} "
          f"(error {c['error_ms']:+.2f} ms, spread {c['spread_ms']:.2f} ms)")
    for kind, bound in (("midi", MIDI_MAX_MS), ("pitch", PITCH_MAX_MS)):
        s = r[kind]
        print(f"{kind:<12} {s['matched']}/{s['n']} drawn  mean {s['mean_ms']:5.1f} ms  p95 {s['p95_ms']:5.1f} ms  "
              f"max {s['max_ms']:5.1f} ms  (bound {bound:.0f} ms)"
              + (f"  never drawn: #{s['missed']}" if s["missed"] else ""))
    if "hardware" in r:
        h = r["hardware"]
        print(f"hardware     runs {[round(x, 1) for x in h['runs_ms']]} ms, range {h['range_ms']} ms, "
              f"driver reports {h['reported_ms']:.1f} ms, failures {h['failed']}")


def _missing() -> str | None:
    if not ENGINE.exists() or not PROBE.exists():
        return "build f0craft-rt and jam_probe first (cmake --build build)"
    if not (UI_DIST / "index.html").exists():
        return "build the UI first (cd ui && npm run build)"
    if not shutil.which("firefox"):
        return "needs firefox for the headless UI"
    if subprocess.run(["pw-jack", "true"], capture_output=True).returncode if shutil.which("pw-jack") else True:
        return "needs PipeWire with pipewire-jack"
    return None


def test_phase4_gate():
    if reason := _missing():
        pytest.skip(reason)
    r = asyncio.run(measure(hardware=False))
    print_report(r)
    assert not gate(r), gate(r)


def test_pairing():
    sent = [{"note": 60, "sent_epoch_ms": 1000.0}, {"note": 67, "sent_epoch_ms": 1250.0}]
    acks = [{"kind": "midi", "note": 67, "painted_epoch_ms": 1262.0}, {"kind": "midi", "note": 60, "painted_epoch_ms": 1011.0},
            {"kind": "midi", "note": 60, "painted_epoch_ms": 990.0}]  # painted before sent: a stale note, ignored
    assert pair_midi(sent, acks) == [11.0, 12.0]
    assert pair_midi(sent + [{"note": 72, "sent_epoch_ms": 1500.0}], acks)[-1] is None
    onsets = [{"midi": 60, "onset_epoch_ms": 0.0}, {"midi": 72, "onset_epoch_ms": 600.0}]
    acks = [{"kind": "pitch", "midi_float": 72.1, "painted_epoch_ms": 50.0},   # wrong pitch for tone 1
            {"kind": "pitch", "midi_float": 60.05, "painted_epoch_ms": 70.0},
            {"kind": "pitch", "midi_float": 71.9, "painted_epoch_ms": 660.0}]
    assert pair_pitch(onsets, acks) == [70.0, 60.0]
    assert stats([10.0, None, 20.0])["missed"] == [1]


if __name__ == "__main__":
    if reason := _missing():
        sys.exit(reason)
    t = time.time()
    result = asyncio.run(measure(hardware="--hardware" in sys.argv))
    print_report(result)
    fails = gate(result)
    print("\nFAIL\n" + "\n".join(fails) if fails else "\nPASS", f"({time.time() - t:.0f} s)")
    sys.exit(1 if fails else 0)
