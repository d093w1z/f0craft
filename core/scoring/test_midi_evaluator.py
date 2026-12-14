import json

import pytest

from core.schema.umds import Track
from core.scoring.midi_evaluator import evaluate, main


def track(notes, role="user_take", tid="t"):
    return Track.model_validate({
        "track_id": tid, "role": role, "instrument": "midi_keyboard",
        "provenance": "live_capture" if role == "user_take" else "human_verified", "algorithm": "usb_midi",
        "notes": [
            {"note_id": f"n_{i}", "pitch_midi": p, "cents_offset": 0.0, "start_sec": s, "duration_sec": d,
             "velocity": v, "confidence": 1.0, "source": "usb_midi"}
            for i, (p, s, d, v) in enumerate(notes)
        ],
    })


REF = track([(60, 0.0, 0.5, 80), (62, 0.5, 0.5, 80), (64, 1.0, 0.5, 80), (65, 1.5, 0.5, 80)], role="melody")


def test_perfect_take():
    r = evaluate(REF, track([(60, 0.0, 0.5, 80), (62, 0.5, 0.5, 80), (64, 1.0, 0.5, 80), (65, 1.5, 0.5, 80)]))
    s = r["summary"]
    assert (s["matched"], s["missed"], s["extra"], s["f1"]) == (4, 0, 0, 1.0)
    assert s["timing_ms"]["max_abs"] == 0.0 and s["velocity_error"]["max_abs"] == 0.0


def test_missed_extra_timing_duration_velocity():
    take = track([
        (60, 0.020, 0.40, 90),   # 20 ms late, 100 ms short, +10 velocity
        (62, 0.470, 0.50, 80),   # 30 ms early
        (63, 1.000, 0.50, 80),   # wrong pitch -> extra (and 64 missed)
        (65, 1.700, 0.50, 80),   # 200 ms late: outside 75 ms -> extra (and 65 missed)
    ])
    r = evaluate(REF, take)
    s = r["summary"]
    assert (s["matched"], s["missed"], s["extra"]) == (2, 2, 2)
    assert s["note_accuracy"] == 0.5 and s["precision"] == 0.5
    n0, n1, n2, n3 = r["notes"]
    assert n0["status"] == "matched" and n0["timing_offset_ms"] == pytest.approx(20.0)
    assert n0["duration_error_ms"] == pytest.approx(-100.0) and n0["velocity_error"] == 10
    assert n1["timing_offset_ms"] == pytest.approx(-30.0)
    assert n2["status"] == n3["status"] == "missed"
    assert s["timing_ms"]["mean"] == pytest.approx(-5.0)
    assert {e["pitch_midi"] for e in r["extra_notes"]} == {63, 65}


def test_latency_offset_and_closest_pair_wins():
    ref = track([(60, 1.0, 0.1, 80), (60, 1.1, 0.1, 80)], role="melody")
    take = track([(60, 1.150, 0.1, 80), (60, 1.050, 0.1, 80)])  # 50 ms systematic input latency
    r = evaluate(ref, take, offset_ms=50.0)
    assert [n["take_note_id"] for n in r["notes"]] == ["n_1", "n_0"]
    assert r["summary"]["timing_ms"]["max_abs"] == pytest.approx(0.0, abs=1e-9)


def test_cli(tmp_path, capsys):
    doc = lambda t: {"schema_version": "1.0.0", "generator": "test", "song_id": "6f1c2a3e-8b4d-4c5e-9f7a-1b2c3d4e5f60",
                     "metadata": {"title": "x", "duration_sec": 2.0, "source_type": "live_capture", "sample_rate": 48000},
                     "tracks": [t.model_dump(mode="json")]}
    (tmp_path / "ref.f0c").write_text(json.dumps(doc(REF)))
    (tmp_path / "take.f0c").write_text(json.dumps(doc(track([(60, 0.01, 0.5, 80)]))))
    assert main([str(tmp_path / "ref.f0c"), str(tmp_path / "take.f0c")]) == 0
    s = json.loads(capsys.readouterr().out)["summary"]
    assert (s["matched"], s["missed"]) == (1, 3)
