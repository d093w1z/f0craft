"""Phase 16 exit gate (spec §9, P16): the phone app's own code (Server.kt, Sync.kt) on this computer,
against a real server over TLS.

1. A song shared to the phone is analysed on the server and playable offline.
2. Takes made offline on both devices all appear on both, none twice.
3. Exercises asked for on one phone come to the other, are for the part as it was played, and takes
   of them are scored but aren't progress in the song. (The language model is a stand-in.)

    . ~/android-tools/env.sh     # or any JAVA_HOME and ANDROID_HOME
    pytest experiments/16-phone-sync -s
"""

from __future__ import annotations

import contextlib
import importlib.util
import json
import os
import re
import sqlite3
import subprocess
import threading
import uuid
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("gate12", ROOT / "experiments/12-two-machines/test_two_machines_gate.py")
gate12 = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gate12)


class Ollama(BaseHTTPRequestHandler):
    """Answers with the phrase it was asked about."""

    def do_POST(self):
        asked = json.loads(self.rfile.read(int(self.headers["content-length"])))["messages"][1]["content"]
        notes = [{"note": n, "tab": t, "beats": 1} for n, t in re.findall(r"^  \d+\. (\S+) \(tab (.+?)(?: or .+?)?\), lasting", asked, re.M)]
        answer = {"feedback": "Good.", "drills": [{"title": "The phrase", "instructions": "Slowly.", "notes": notes}]}
        body = json.dumps({"message": {"content": json.dumps(answer)}}).encode()
        self.send_response(200)
        self.send_header("content-length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


def test_phone_and_desktop_share_songs_and_takes(tmp_path, monkeypatch):
    if not os.environ.get("ANDROID_HOME"):
        pytest.skip("needs the Android tools (ANDROID_HOME, JAVA_HOME)")
    ollama = ThreadingHTTPServer(("127.0.0.1", 0), Ollama)
    threading.Thread(target=ollama.serve_forever, daemon=True).start()
    monkeypatch.setenv("F0CRAFT_OLLAMA_URL", f"http://127.0.0.1:{ollama.server_port}")
    wav, midi, notes = gate12.gate5.make_song(tmp_path)
    with gate12.two_machines(tmp_path) as (server, desk, code):
        api = gate12.gate5.Api(f"http://127.0.0.1:{desk.port}/api/v1")
        with midi.open("rb") as f:
            song = api("POST", "/songs/import", files={"file": ("Desktop song.mid", f)})["song_id"]
        ref = api("GET", f"/songs/{song}")["tracks"][0]["track_id"]
        take = {"take_id": str(uuid.uuid4()), "song_id": song, "reference_track_id": ref, "instrument": "midi", "user_take": {
            "track_id": "t", "role": "user_take", "instrument": "midi_keyboard", "provenance": "live_capture", "algorithm": "usb_midi",
            "notes": [{"note_id": f"n{i}", "pitch_midi": p, "cents_offset": 0, "start_sec": a, "duration_sec": 0.2, "velocity": 90,
                       "confidence": 1, "source": "usb_midi"} for i, (a, _, p) in enumerate(notes)]}}
        api("POST", "/sessions", take)

        with midi.open("rb") as f:  # removed on the desktop; a phone still has it
            extra = api("POST", "/songs/import", files={"file": ("Removed.mid", f)})["song_id"]
        removed = api("GET", f"/songs/{extra}")
        api("DELETE", f"/songs/{extra}")

        env = os.environ | {"F0CRAFT_TEST_SERVER": f"127.0.0.1:{server.port}", "F0CRAFT_TEST_CODE": code.strip(), "F0CRAFT_TEST_WAV": str(wav),
                            "F0CRAFT_TEST_DESKTOP": json.dumps({"song": song, "take": take["take_id"], "removed": removed})}
        gradle = ROOT / "android/gradlew"
        r = subprocess.run([gradle, "--no-daemon", "-q", ":app:testDebugUnitTest", "--tests", "f0craft.live.SyncTest", "--rerun"],
                           cwd=ROOT / "android", env=env, capture_output=True, text=True)
        assert r.returncode == 0, (r.stdout + r.stderr)[-4000:]

        # The desktop sees the phone's take too, in its own time and place.
        with contextlib.closing(sqlite3.connect(server.data / "f0craft.sqlite")) as c:
            assert c.execute("SELECT count(*) FROM practice_sessions").fetchone()[0] == 3  # the desktop's, the phone's, the exercise
            assert c.execute("SELECT count(*) FROM songs").fetchone()[0] == 3  # the desktop's, the phone's, the recording
        ode = next(s for s in api("GET", "/songs") if s["title"] == "Ode to Joy")
        rows = api("GET", f"/sessions?song_id={ode['song_id']}")
        rows = [r for r in rows if not r["reference_track_id"].startswith("drill_")]
        (row,) = rows
        assert row["composite_score"] > 90
