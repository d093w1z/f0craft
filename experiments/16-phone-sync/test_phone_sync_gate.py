"""Phase 16 exit gate (spec §9, P16): the phone app's own code (Server.kt, Sync.kt) on this computer,
against a real server over TLS.

1. A song shared to the phone is analysed on the server and playable offline.
2. Takes made offline on both devices all appear on both, none twice.

    . ~/android-tools/env.sh     # or any JAVA_HOME and ANDROID_HOME
    pytest experiments/16-phone-sync -s
"""

from __future__ import annotations

import contextlib
import importlib.util
import json
import os
import sqlite3
import subprocess
import uuid
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("gate12", ROOT / "experiments/12-two-machines/test_two_machines_gate.py")
gate12 = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gate12)


def test_phone_and_desktop_share_songs_and_takes(tmp_path):
    if not os.environ.get("ANDROID_HOME"):
        pytest.skip("needs the Android tools (ANDROID_HOME, JAVA_HOME)")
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

        env = os.environ | {"F0CRAFT_TEST_SERVER": f"127.0.0.1:{server.port}", "F0CRAFT_TEST_CODE": code.strip(), "F0CRAFT_TEST_WAV": str(wav),
                            "F0CRAFT_TEST_DESKTOP": json.dumps({"song": song, "take": take["take_id"]})}
        gradle = ROOT / "android/gradlew"
        r = subprocess.run([gradle, "--no-daemon", "-q", ":app:testDebugUnitTest", "--tests", "f0craft.live.SyncTest", "--rerun"],
                           cwd=ROOT / "android", env=env, capture_output=True, text=True)
        assert r.returncode == 0, (r.stdout + r.stderr)[-4000:]

        # The desktop sees the phone's take too, in its own time and place.
        with contextlib.closing(sqlite3.connect(server.data / "f0craft.sqlite")) as c:
            assert c.execute("SELECT count(*) FROM practice_sessions").fetchone()[0] == 2
            assert c.execute("SELECT count(*) FROM songs").fetchone()[0] == 3  # the desktop's, the phone's, the recording
        ode = next(s for s in api("GET", "/songs") if s["title"] == "Ode to Joy")
        (row,) = api("GET", f"/sessions?song_id={ode['song_id']}")
        assert row["composite_score"] > 90
