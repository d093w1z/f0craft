"""Phase 13 exit gate (spec §9, P13):

- two hours with no dropouts and no lost take
- unplugging and replugging a mic or keyboard recovers without a restart

Runs the engine on a PipeWire of its own, in a temporary XDG_RUNTIME_DIR, so nothing here can touch
the audio system in use. Its hardware is fake_device: pulling a plug is ending that process.

    pytest experiments/13-reliability -s                  # about 2 minutes, with a 1-minute soak
    F0CRAFT_SOAK_MIN=120 pytest experiments/13-reliability -s -k soak      # the gate's two hours
"""

from __future__ import annotations

import asyncio
import contextlib
import json
import os
import shutil
import signal
import subprocess
import tempfile
import time
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
ENGINE = ROOT / "build/engine-rt/f0craft-rt"
FAKE = ROOT / "build/experiments/13-reliability/fake_device"
PORT = 9023
DELAY = 4800  # samples from the fake headset's speakers to its mic
SCALE = [60, 62, 64, 65, 67, 69, 71, 72]
SOAK_MIN = float(os.environ.get("F0CRAFT_SOAK_MIN", "1"))

pytestmark = pytest.mark.skipif(not ENGINE.exists() or not FAKE.exists() or not shutil.which("pipewire") or not shutil.which("pw-jack"),
                                reason="needs the engine build and PipeWire with pipewire-jack")


class Rig:
    """A private PipeWire with devices that can be plugged in and pulled."""

    def __init__(self, tmp: Path):
        self.run = Path(tempfile.mkdtemp(prefix="f0c-pw-"))  # a short path: sockets allow 108 characters
        self.env = os.environ | {"XDG_RUNTIME_DIR": str(self.run)}
        self.env.pop("PIPEWIRE_REMOTE", None)
        self.takes = tmp / "takes"
        self.log = tmp / "engine.log"
        self.procs: dict[str, subprocess.Popen] = {}
        self.server_start()

    def server_start(self):
        self.procs["pipewire"] = subprocess.Popen(["pipewire"], env=self.env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for _ in range(50):
            if (self.run / "pipewire-0").exists():
                return
            time.sleep(0.1)
        raise RuntimeError("the private PipeWire did not start")

    def plug(self, name: str, *kind):
        self.procs[name] = subprocess.Popen(["pw-jack", str(FAKE), name, *map(str, kind)], env=self.env)
        time.sleep(0.3)

    def engine(self, *args) -> subprocess.Popen:
        p = subprocess.Popen(["pw-jack", str(ENGINE), "--port", str(PORT), "--takes", str(self.takes), *args], env=self.env,
                             stderr=self.log.open("a"))
        self.procs["engine"] = p
        return p

    def stop(self, name: str, sig=signal.SIGTERM) -> int:
        p = self.procs.pop(name)
        p.send_signal(sig)
        try:
            return p.wait(10)
        except subprocess.TimeoutExpired:
            p.kill()
            raise

    def close(self):
        stuck = []
        for name in reversed(list(self.procs)):
            try:
                self.stop(name)
            except subprocess.TimeoutExpired:
                stuck.append(name)
        shutil.rmtree(self.run, ignore_errors=True)
        assert not stuck, f"did not stop when asked: {stuck}"


@pytest.fixture
def rig(tmp_path):
    r = Rig(tmp_path)
    yield r
    r.close()


class Client:
    def __init__(self, ws):
        self.ws, self.t, self.takes, self.results = ws, {}, [], []
        self.reader = asyncio.create_task(self.read())

    async def read(self):
        async for m in self.ws:
            m = json.loads(m)
            if m["type"] == "telemetry":
                self.t = m
            elif m["type"] == "session_take":
                self.takes.append(m)
            elif m["type"] == "command_result":
                self.results.append(m)

    async def send(self, action: str, **params):
        await self.ws.send(json.dumps({"type": "command", "action": action, "params": params}))

    async def until(self, what, timeout: float = 10, why: str = ""):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            if self.t and what(self.t):
                return self.t
            await asyncio.sleep(0.02)
        raise AssertionError(f"not within {timeout} s: {why}; links {self.t.get('audio_links')}, calibration {self.t.get('calibration')}")

    async def jam(self, seconds: float = 600, kind: str = "voice", **more):
        await self.send("set_instrument", kind=kind)
        await self.send("start_jam", duration_sec=seconds, tag={"kind": "song", "song_id": "s", "track_id": "t"}, **more)
        await self.until(lambda t: t["transport_state"] == "playing", why="the jam starts")

    async def stop(self) -> dict:
        n = len(self.takes)
        await self.send("stop_jam")
        for _ in range(1000):
            if len(self.takes) > n:
                return self.takes[-1]
            await asyncio.sleep(0.02)
        raise AssertionError("no take after the jam")


@contextlib.asynccontextmanager
async def client(timeout: float = 10):
    import websockets

    end = time.monotonic() + timeout
    while True:
        try:
            ws = await websockets.connect(f"ws://127.0.0.1:{PORT}/stream", max_size=None, open_timeout=timeout)
            break
        except OSError:
            if time.monotonic() > end:
                raise
            await asyncio.sleep(0.1)
    c = Client(ws)
    try:
        await c.until(lambda t: t, why="telemetry")
        yield c
    finally:
        c.reader.cancel()
        await ws.close()


def on_mic(name: str):
    return lambda t: t["audio_links"]["mic_port"].startswith(name + ":") and t["audio_links"]["output_port"].startswith(name + ":")


def test_plain_errors(rig):
    """A second engine, or one without an audio system, says what is wrong and exits 1."""
    rig.plug("Headset", "audio", DELAY)
    rig.engine()

    async def go():
        async with client() as c:
            second = subprocess.run(["pw-jack", str(ENGINE), "--port", str(PORT)], env=rig.env, capture_output=True, text=True, timeout=10)
            assert second.returncode == 1 and f"cannot listen on 127.0.0.1:{PORT}" in second.stderr, second
            none = subprocess.run(["pw-jack", str(ENGINE), "--port", str(PORT + 1)], env=rig.env | {"XDG_RUNTIME_DIR": "/nonexistent"},
                                  capture_output=True, text=True, timeout=10)
            assert none.returncode == 1 and "Is PipeWire running?" in none.stderr, none
            for bad in ("[1]", "7", '"x"', "{", '{"type": 1}', '{"type": "command", "action": 5}', '{"type": "command", "params": 3}',
                        '{"type": "command", "action": "start_jam", "params": {"duration_sec": "x"}}',
                        '{"type": "command", "action": "take_saved", "params": {"take_id": "../../x"}}'):
                await c.ws.send(bad)
            clock = c.t["sample_clock"]
            await c.until(lambda t: t["sample_clock"] > clock + 24000, why="the engine is still running")

    asyncio.run(go())


def test_mic_unplugged_and_back(rig):
    rig.plug("Headset", "audio", DELAY)
    rig.engine()

    async def go():
        async with client() as c:
            await c.until(on_mic("Headset"), why="the headset is found")
            rig.plug("Builtin", "audio", 100, "quiet")
            await c.send("set_calibration", round_trip_samples=6000)
            await c.until(lambda t: t["calibration"]["state"] == "done", why="calibrated")
            uid = c.t["calibration"]["device_uid"]
            await c.jam()
            await asyncio.sleep(4)
            rig.stop("Headset", signal.SIGKILL)
            t = await c.until(on_mic("Builtin"), why="the other device stands in")
            t = await c.until(lambda t: t["calibration"]["device_uid"] != uid, why="another setup")
            assert t["calibration"]["state"] == "uncalibrated", "the headset's delay must not be used for another device"
            await asyncio.sleep(2)
            rig.plug("Headset", "audio", DELAY)
            t = await c.until(on_mic("Headset"), why="back to the headset")
            await c.until(lambda t: t["calibration"]["device_uid"] == uid and t["calibration"]["round_trip_samples"] == 6000,
                          why="its calibration is back")
            await asyncio.sleep(4)
            end = c.t["song_time_sec"]
            take = await c.stop()
            starts = [n["start_sec"] for n in take["takes"]["audio"]["notes"]]
            assert sum(s < 4 for s in starts) >= 6 and sum(s > end - 3.5 for s in starts) >= 5, starts
            assert take["compensation_ms"]["mic"] == 125.0

    asyncio.run(go())


def test_keyboard_unplugged_and_back(rig):
    rig.plug("Headset", "audio", DELAY, "quiet")
    rig.plug("Keys", "midi")
    rig.engine()

    async def go():
        async with client() as c:
            await c.jam(kind="keyboard")
            await asyncio.sleep(2)
            for _ in range(2):  # pulled with a key down, twice
                await c.until(lambda t: t["active_midi_notes"] and t["active_midi_notes"][0]["held_ms"] < 100, why="a note is held")
                rig.stop("Keys", signal.SIGKILL)
                await c.until(lambda t: not t["active_midi_notes"], 3, why="the held note is let go")
                rig.plug("Keys", "midi")
                await c.until(lambda t: t["active_midi_notes"], 3, why="the keyboard is heard again")
                await asyncio.sleep(2)
            take = await c.stop()
            notes = take["takes"]["midi"]["notes"]
            assert len(notes) >= 12 and max(n["duration_sec"] for n in notes) < 1.6, notes

    asyncio.run(go())


def test_takes_are_kept_until_saved(rig):
    """No tab open, the engine stopped in the middle of a jam: every take is there afterwards, once."""
    rig.plug("Headset", "audio", DELAY)
    p = rig.engine()

    async def go():
        async with client() as c:
            await c.jam(3)  # finishes by itself with nobody there
        await asyncio.sleep(5)
        async with client() as c:
            assert not c.takes
            await c.jam()
            await asyncio.sleep(3)
        assert rig.stop("engine") == 0 and p.returncode == 0
        assert len(list(rig.takes.glob("*.json"))) == 2 and not list(rig.takes.glob("*.part"))

        rig.engine()
        async with client() as c:
            await c.send("send_takes")
            while len(c.takes) < 2:
                await asyncio.sleep(0.02)
            assert {t["reason"] for t in c.takes} == {"finished", "stopped"} and all(len(t["takes"]["audio"]["notes"]) >= 4 for t in c.takes)
            await c.send("take_saved", take_id=c.takes[0]["take_id"])
            await c.send("take_saved", take_id=c.takes[1]["take_id"], refused=True)
            await asyncio.sleep(0.3)
            await c.send("send_takes")
            await asyncio.sleep(0.5)
            assert len(c.takes) == 2
        assert [f.suffix for f in rig.takes.iterdir()] == [".refused"]

    asyncio.run(asyncio.wait_for(go(), 60))


def test_audio_system_restarts(rig):
    rig.plug("Headset", "audio", DELAY)
    p = rig.engine()

    async def go():
        async with client() as c:
            await c.jam()
            await asyncio.sleep(3)
            rig.stop("pipewire")
            rig.stop("Headset", signal.SIGKILL)
            await asyncio.sleep(3)
        assert p.poll() is None, rig.log.read_text()
        rig.server_start()
        rig.plug("Headset", "audio", DELAY)
        async with client() as c:
            await c.until(on_mic("Headset"), why="the headset is found again")
            await c.send("send_takes")
            while not c.takes:
                await asyncio.sleep(0.02)
            assert len(c.takes[0]["takes"]["audio"]["notes"]) >= 4
            await c.jam(kind="voice")
            await asyncio.sleep(2)
            assert (await c.stop())["takes"]["audio"]["notes"]
        assert p.poll() is None

    asyncio.run(asyncio.wait_for(go(), 60))


def test_soak(rig):
    """One long looped take: everything the fake devices played is in it, and memory settles."""
    rig.plug("Headset", "audio", DELAY)
    rig.plug("Keys", "midi")
    p = rig.engine()

    def rss_mb() -> float:
        return int(next(x for x in Path(f"/proc/{p.pid}/status").read_text().splitlines() if x.startswith("VmRSS")).split()[1]) / 1000

    async def go():
        async with client() as c:
            await c.jam(16, "voice", loop=True, metronome_enabled=False)
            before, lost, t0 = rss_mb(), c.t["stats"]["lost_samples"], c.t["sample_clock"]
            end = time.monotonic() + 60 * SOAK_MIN
            while time.monotonic() < end:
                await asyncio.sleep(min(5, max(0.1, end - time.monotonic())))
                assert p.poll() is None, rig.log.read_text()
            t = c.t
            take = await c.stop()
            played = (t["sample_clock"] - t0) / 48000
            s, want = t["stats"], played * 2
            audio, midi = (take["takes"][k]["notes"] for k in ("audio", "midi"))
            print(f"\n{played / 60:.1f} min: {len(audio)} sung and {len(midi)} keyboard notes of {want:.0f}; lost samples "
                  f"{s['lost_samples'] - lost}, dropped {s['input_drops']} audio / {s['midi_drops']} MIDI; "
                  f"memory {before:.0f} -> {rss_mb():.0f} MB; take {len(json.dumps(take)) / 1e6:.1f} MB")
            assert s["input_drops"] == s["midi_drops"] == 0 and s["lost_samples"] == lost, s
            assert abs(len(audio) - want) <= 3 and abs(len(midi) - want) <= 3
            assert {round(n["pitch_midi"]) for n in audio} == set(SCALE) and max(n["duration_sec"] for n in audio) < 0.6
            # 12 MB a minute of nothing would be 1.4 GB here: what is kept is the take itself.
            assert rss_mb() - before < 60 + 6 * played / 60, "memory grows"

    asyncio.run(go())
