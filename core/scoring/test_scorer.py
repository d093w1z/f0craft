import pytest

from core.schema.umds import Track
from core.scoring.scorer import score


def track(notes, role="melody", provenance="algorithmic", harmonica=False):
    out = []
    for i, n in enumerate(notes):
        pitch, start = n[0], n[1]
        cents = n[2] if len(n) > 2 else 0.0
        bend = n[3] if len(n) > 3 else 0
        out.append({"note_id": f"n{i}", "pitch_midi": pitch, "cents_offset": cents, "start_sec": start,
                    "duration_sec": 0.3, "velocity": 80, "confidence": 1.0, "source": "test",
                    "instrument_meta": {"instrument": "harmonica", "bend_semitones": bend} if harmonica else None})
    return Track.model_validate({"track_id": role, "role": role, "instrument": "x", "provenance": provenance,
                                 "notes": out}, strict=False)


MELODY = [(60, 1.0), (62, 1.5), (64, 2.0), (65, 2.5), (67, 3.0), (69, 3.5)]


def test_perfect_take_scores_100():
    r = score(track(MELODY), track(MELODY, "user_take", "live_capture"))
    assert r["summary"]["matched"] == 6 and r["summary"]["composite_score"] == pytest.approx(100)


def test_strict_timing_and_tolerance():
    late = [(p, t + 0.030) for p, t in MELODY[:5]] + [(69, 3.5 + 0.100)]  # last note 100 ms late: outside 75 ms
    r = score(track(MELODY), track(late, "user_take"))
    s = r["summary"]
    assert s["matched"] == 5 and s["missed"] == 1 and s["extra"] == 1
    assert s["timing_ms"]["mean"] == pytest.approx(30, abs=0.01)  # dragging


def test_dtw_ignores_tempo_and_skips_missed_and_extra_notes():
    slow = [(p, 10 + 2 * t) for p, t in MELODY]  # half speed, starting much later
    slow.pop(2)                                  # missed E4
    slow.insert(3, (70, 10 + 2 * 2.7))           # stray Bb4
    r = score(track(MELODY), track(slow, "user_take"), mode="dtw_practice")
    s = r["summary"]
    assert s["matched"] == 5 and s["missed"] == 1 and s["extra"] == 1
    assert s["tempo_ratio"] == pytest.approx(0.5, rel=1e-6)
    assert s["timing_ms"]["max_abs"] == pytest.approx(0, abs=1e-6) and s["timing_score"] == pytest.approx(1)
    # strict mode would have matched nothing
    assert score(track(MELODY), track(slow, "user_take"))["summary"]["matched"] == 0


def test_dtw_pairs_repeated_notes_by_time():
    row = [(60, 1.0), (60, 2.0), (60, 3.0), (60, 4.0), (62, 5.0), (64, 6.0), (62, 7.0), (60, 8.0)]
    for lost in range(4):  # whichever of the repeated notes is missed, the others are still on time
        sung = [(p, 2 + t) for i, (p, t) in enumerate(row) if i != lost]
        r = score(track(row), track(sung, "user_take"), mode="dtw_practice")
        assert r["summary"]["matched"] == 7 and r["notes"][lost]["status"] == "missed"
        assert r["summary"]["timing_ms"]["max_abs"] == pytest.approx(0, abs=1e-6)


def test_loop_passes_repeat_the_reference():
    take = [(p, t + k * 2.0) for k in range(3) for p, t in MELODY if 2.0 <= t < 4.0]  # loop 2..4 s, three passes
    r = score(track(MELODY), track(take, "user_take"), loop=(2.0, 4.0))
    assert r["summary"]["reference_notes"] == 12 and r["summary"]["matched"] == 12


def test_harmonica_intonation():
    ref = track([(62, 1.0), (69, 2.0, 0, -2)], harmonica=True)            # -1, then -3'' (whole-step bend)
    take = track([(62, 1.02, 12.0), (69, 2.03, -45.0, -2)], "user_take", harmonica=True)
    s = score(ref, take, instrument="harmonica")["summary"]
    i = s["intonation"]
    assert i["steady_rms_cents"] == pytest.approx(12) and i["steady_pass"]
    assert i["bent_rms_cents"] == pytest.approx(45) and not i["bent_pass"]
    # bend 45 c off with a 30 c threshold: score 2 - 45/30 = 0.5; steady within threshold: 1
    assert i["score"] == pytest.approx(0.75)
    assert 0 < s["composite_score"] < 100


def test_velocity_counts_only_against_played_references():
    played = track(MELODY, provenance="live_capture")
    soft = Track.model_validate({**track(MELODY, "user_take").model_dump(),
                                 "notes": [n.model_dump() | {"velocity": 40} for n in track(MELODY).notes]}, strict=False)
    assert score(played, soft)["summary"]["velocity_scored"]
    assert score(played, soft)["summary"]["composite_score"] < 100
    assert score(track(MELODY), soft)["summary"]["composite_score"] == pytest.approx(100)


def test_end_sec_counts_unplayed_notes():
    r = score(track(MELODY), track(MELODY[:4], "user_take"))
    assert r["summary"]["missed"] == 0  # stopped early: the rest isn't expected
    r = score(track(MELODY), track(MELODY[:4], "user_take"), end_sec=4.0)
    assert r["summary"]["missed"] == 2  # the jam ran on past 3.0 and 3.5


def test_self_paced_single_chord_has_no_tempo():
    s = score(track([(60, 1.0), (64, 1.0), (67, 1.0)]), track([(60, 3.0), (64, 3.01), (67, 3.02)], "user_take"), mode="dtw_practice")["summary"]
    assert s["matched"] == 3 and s["tempo_ratio"] is None and s["timing_ms"]["max_abs"] == pytest.approx(10)


def test_start_sec_leaves_out_what_came_before():
    """A loop taken up in the middle, after a change of speed: the first time round begins there."""
    take = [(p, t) for p, t in MELODY if 2.5 <= t < 3] + [(p, t + 2) for p, t in MELODY if 1 <= t < 3]
    s = score(track(MELODY), track(take, "user_take"), loop=(1.0, 3.0), start_sec=2.2, end_sec=5.0)["summary"]
    assert (s["reference_notes"], s["matched"], s["missed"]) == (5, 5, 0)
