"""Phase 12 exit gate (spec §9, P12). The server and the workstation are separate processes with separate
data and login folders, joined by TLS on a real socket, as they are on two machines.

1. The practice loop works with the API on the server: P5's whole gate, run through the relay.
2. Requests without a login are refused, and the login goes to no other server.
3. Live playing goes on if the server stops, and takes made meanwhile arrive later, once each.

    cmake --build build
    pytest experiments/12-two-machines -s
"""

from __future__ import annotations

import contextlib
import importlib.util
import os
import re
import socket
import sqlite3
import subprocess
import sys
import time
import uuid
from pathlib import Path

import httpx2
import pytest

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("gate5", ROOT / "experiments/06-practice-loop/test_practice_loop_gate.py")
gate5 = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gate5)


def free_port() -> int:
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class Machine:
    """A computer with its own data and login."""

    def __init__(self, home: Path, model: str | None = None):
        self.data, self.config, self.port, self.p = home / "data", home / "config", free_port(), None
        self.env = os.environ | {"F0CRAFT_DATA": str(self.data), "F0CRAFT_CONFIG": str(self.config), "F0CRAFT_API_PORT": str(self.port)}
        if model:
            self.env["F0CRAFT_TUTOR_MODEL"] = model

    def run(self, *args: str, stdin: str = "") -> subprocess.CompletedProcess:
        return subprocess.run([sys.executable, "-m", "api.login", *args], cwd=ROOT, env=self.env, input=stdin, capture_output=True, text=True)

    def start(self, *args: str) -> None:
        self.p = subprocess.Popen([sys.executable, "-m", "api.main", *args], cwd=ROOT, env=self.env,
                                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for _ in range(150):
            with socket.socket() as s:
                if s.connect_ex(("127.0.0.1", self.port)) == 0:
                    return
            time.sleep(0.1)
        raise RuntimeError("it did not start")

    def stop(self) -> None:
        if self.p:
            self.p.kill()  # as a power cut would
            self.p.wait()
            self.p = None


@contextlib.contextmanager
def two_machines(home: Path, model: str | None = None):
    server, desk = Machine(home / "server", model), Machine(home / "desk")
    try:
        server.start("--serve")
        code = server.run("code").stdout
        r = desk.run("connect", f"127.0.0.1:{server.port}", stdin=code)
        assert r.returncode == 0, r.stderr
        desk.start()
        yield server, desk, code
    finally:
        server.stop()
        desk.stop()


def counts(m: Machine, table: str) -> int:
    with contextlib.closing(sqlite3.connect(m.data / "f0craft.sqlite")) as c:
        return c.execute(f"SELECT count(*) FROM {table}").fetchone()[0]


def test_practice_loop_through_the_server(monkeypatch, tmp_path):
    if reason := gate5._missing():
        pytest.skip(reason)

    @contextlib.contextmanager
    def api_server(data: Path, model: str | None):
        with two_machines(tmp_path, model) as (server, desk, _):
            data.symlink_to(server.data)  # where P5's gate looks for the database
            yield gate5.Api(f"http://127.0.0.1:{desk.port}/api/v1")
            assert counts(desk, "hardware_profiles") == 1 and counts(desk, "songs") == 0

    monkeypatch.setattr(gate5, "api_server", api_server)
    r = gate5.measure(2, None)
    gate5.print_report(r)
    assert r["db"].pop("hardware_profiles") == 0  # the calibration belongs to the computer with the mic
    r["db"]["hardware_profiles"] = 1
    assert not gate5.gate(r, 2), gate5.gate(r, 2)


def test_a_login_is_needed(tmp_path):
    with two_machines(tmp_path) as (server, desk, code):
        base = f"https://127.0.0.1:{server.port}"
        for headers in ({}, {"Authorization": "Bearer x"}, {"Authorization": "Bearer"}, {"Authorization": b"Bearer \xe9"},
                        {"Authorization": "Basic Og=="}):
            for method, path in (("GET", "/api/v1/songs"), ("POST", "/api/v1/songs/import"), ("PUT", "/api/v1/hardware/calibration"),
                                 ("GET", "/api/v1/nothing"), ("GET", "/docs"), ("GET", "/openapi.json"), ("GET", "/"), ("OPTIONS", "/api/v1/songs")):
                r = httpx2.request(method, base + path, headers=headers, verify=False)
                assert r.status_code == 401, (method, path, headers, r.status_code)
        with pytest.raises(httpx2.HTTPError):  # no unencrypted way in
            httpx2.get(f"http://127.0.0.1:{server.port}/api/v1/songs")

        # The code is needed whole: a wrong password, and another server's certificate.
        was = (desk.config / "connection.json").read_text()
        flat = re.sub(r"[-\s]", "", code)
        wrong = "a" if flat[-1] != "a" else "b"
        assert "didn't accept" in desk.run("connect", f"127.0.0.1:{server.port}", stdin=flat[:-1] + wrong).stderr
        wrong = "a" if flat[0] != "a" else "b"
        assert "isn't the server" in desk.run("connect", f"127.0.0.1:{server.port}", stdin=wrong + flat[1:]).stderr
        assert (desk.config / "connection.json").read_text() == was
        for m, name in ((server, "server.pem"), (server, "server-password"), (desk, "connection.json")):
            assert (m.config / name).stat().st_mode & 0o77 == 0, name

        # A website open in the workstation's browser can't use the relay's login.
        relay = f"http://127.0.0.1:{desk.port}/api/v1/songs"
        assert httpx2.get(relay).status_code == 200
        assert httpx2.get(relay, headers={"Origin": "https://example.com"}).status_code == 403
        assert httpx2.get(relay, headers={"Host": "example.com"}).status_code == 403

        # A server that got a new password: not a 4xx, or the page would give up on a waiting take.
        server.stop()
        (server.config / "server-password").unlink()
        server.start("--serve")
        r = httpx2.post(f"http://127.0.0.1:{desk.port}/api/v1/sessions", json={})
        assert r.status_code == 503 and "connect again" in r.json()["detail"]


def test_playing_goes_on_without_the_server(tmp_path):
    wav, midi, notes = gate5.make_song(tmp_path)
    with two_machines(tmp_path) as (server, desk, _):
        api = gate5.Api(f"http://127.0.0.1:{desk.port}/api/v1")
        with midi.open("rb") as f:
            tune = api("POST", "/songs/import", files={"file": ("tune.mid", f)})["song_id"]
        with wav.open("rb") as f:
            job = api("POST", "/songs/import", files={"file": ("tune.wav", f)})["job_id"]
        for _ in range(600):
            if (j := api("GET", f"/jobs/{job}"))["state"] not in ("queued", "running"):
                break
            time.sleep(0.5)
        assert j["state"] == "done", j
        song = next(s for s in api("GET", "/songs") if s["song_id"] == j["song_id"])
        assert song["tracks"] and Path(song["audio_path"]).is_relative_to(desk.data)

        # Opening the songs is all that is done while the server is there.
        for s in (tune, j["song_id"]):
            doc = api("GET", f"/songs/{s}")
            api("GET", f"/sessions?song_id={s}")
        for _ in range(100):
            if Path(song["audio_path"]).exists():
                break
            time.sleep(0.1)
        assert Path(song["audio_path"]).read_bytes() == wav.read_bytes()

        server.stop()
        r = httpx2.get(f"{api.base}/songs")
        assert r.status_code == 200 and "isn't answering" in r.headers["X-F0Craft-Away"] and len(r.json()) == 2
        assert api("GET", f"/songs/{j['song_id']}") == doc
        for rate in (1.0, 0.75):
            assert Path(api("POST", "/stretch", {"audio_path": song["audio_path"], "rate": rate})["audio_path"]).stat().st_size
        ref = next(s for s in api("GET", "/songs") if s["song_id"] == tune)["tracks"][0]["track_id"]
        assert Path(api("POST", f"/songs/{tune}/tracks/{ref}/guide")["audio_path"]).stat().st_size
        cal = {"device_uid": "mic", "device_name": "Mic", "sample_rate": 48000, "buffer_size": 256, "input_latency_offset_ms": 12.5}
        api("PUT", "/hardware/calibration", cal)
        assert api("GET", "/hardware/calibration?device_uid=mic")["input_latency_offset_ms"] == 12.5
        assert httpx2.get(f"{api.base}/songs/{uuid.uuid4()}").status_code == 503  # never seen: not a 404

        # A take made meanwhile: the page sends it every few seconds until it is stored.
        take = {"take_id": str(uuid.uuid4()), "song_id": tune, "reference_track_id": ref, "instrument": "midi", "user_take": {
            "track_id": "t", "role": "user_take", "instrument": "midi_keyboard", "provenance": "live_capture", "algorithm": "usb_midi",
            "notes": [{"note_id": f"n{i}", "pitch_midi": p, "cents_offset": 0, "start_sec": a, "duration_sec": 0.2, "velocity": 90,
                       "confidence": 1, "source": "usb_midi"} for i, (a, _, p) in enumerate(notes)]}}
        tries = [httpx2.post(f"{api.base}/sessions", json=take).status_code for _ in range(3)]
        assert tries == [503] * 3
        server.start("--serve")
        time.sleep(3.1)  # the relay looks again after 3 s
        first, again = api("POST", "/sessions", take), api("POST", "/sessions", take)
        assert first["session_id"] == again["session_id"] == take["take_id"] and first["summary"]["matched"] == len(notes)
        assert counts(server, "practice_sessions") == 1
        r = httpx2.get(f"{api.base}/songs")
        assert "X-F0Craft-Away" not in r.headers


def test_backup_names_the_server(tmp_path):
    """It would save the old library here, and look as if the one in use was saved."""
    with two_machines(tmp_path) as (server, desk, _):
        r = subprocess.run([sys.executable, "-m", "api.backup", "backup", str(tmp_path / "b.zip")], cwd=ROOT, env=desk.env, capture_output=True, text=True)
        assert r.returncode and "run it there" in r.stderr
        r = subprocess.run([sys.executable, "-m", "api.backup", "backup", str(tmp_path / "b.zip")], cwd=ROOT, env=server.env, capture_output=True, text=True)
        assert r.returncode == 0, r.stderr
        assert desk.run("disconnect").returncode == 0 and not (desk.data / "server-cache").exists()
