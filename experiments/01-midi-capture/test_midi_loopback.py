"""Phase 1 exit gate: virtual ALSA loopback, 1,000-note stress test.

Runs midi_loopback_stress (C++), validates its UMDS output with the Pydantic
models and scores the captured take against the reference.

    pytest experiments/01-midi-capture -s       # or: python experiments/01-midi-capture/test_midi_loopback.py
"""

import json
import os
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from core.schema.umds import load  # noqa: E402
from core.scoring.midi_evaluator import evaluate  # noqa: E402

BUILD = Path(os.environ.get("F0CRAFT_BUILD_DIR", ROOT / "build"))
EXE = BUILD / "experiments/01-midi-capture/midi_loopback_stress"
JITTER_GATE_MS = 5.0

pytestmark = pytest.mark.skipif(not Path("/dev/snd/seq").exists(), reason="ALSA sequencer not available")


def run(mode: str, out: Path, notes: int = 1000) -> dict:
    assert EXE.exists(), f"build the C++ targets first (missing {EXE})"
    proc = subprocess.run([EXE, "--mode", mode, "--notes", str(notes), "--out", out], capture_output=True, text=True)
    assert proc.returncode in (0, 1), proc.stderr
    return json.loads((out / "stats.json").read_text())


def test_scheduled_1000_notes(tmp_path):
    stats = run("scheduled", tmp_path)
    print(json.dumps(stats, indent=2))
    assert stats["sent_events"] == stats["received_events"]
    assert stats["lost_events"] == stats["queue_drops"] == stats["kernel_overruns"] == stats["mismatched_events"] == 0
    assert stats["timing"]["jitter_max_abs_dev_ms"] < JITTER_GATE_MS

    ref_doc, take_doc = load(tmp_path / "reference.f0c"), load(tmp_path / "take.f0c")  # C++ -> Pydantic
    ref, take = ref_doc.tracks[0], take_doc.tracks[0]
    assert take.provenance == "live_capture" and take.algorithm == "usb_midi" and take.role == "user_take"
    assert all(n.source == "usb_midi" and n.confidence == 1.0 for n in take.notes)

    s = evaluate(ref, take)["summary"]
    print(json.dumps(s, indent=2))
    assert s["reference_notes"] == s["take_notes"] == s["matched"] == 1000
    assert s["missed"] == s["extra"] == 0
    assert s["timing_ms"]["max_abs"] < JITTER_GATE_MS
    assert s["duration_error_ms"]["max_abs"] < JITTER_GATE_MS
    assert s["velocity_error"]["max_abs"] == 0.0
    assert sum(n.pitch_contour is not None for n in take.notes) == sum(n.pitch_contour is not None for n in ref.notes) > 0


def test_burst_1000_notes_no_drops(tmp_path):
    stats = run("burst", tmp_path)
    assert stats["sent_events"] == stats["received_events"]
    assert stats["lost_events"] == stats["queue_drops"] == stats["kernel_overruns"] == stats["mismatched_events"] == 0
    assert stats["pass"]


if __name__ == "__main__":
    sys.exit(pytest.main([__file__, "-s", "-q"]))
