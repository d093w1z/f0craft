import pytest

from core.schema.umds import Track
from core.scoring.chord_scorer import score_chords


def track(*chords, role="chords"):
    """(symbol, start, end): quality from the symbol's suffix."""
    q = {"": "maj", "m": "min", "7": "7", "m7": "min7", "sus2": "sus2", "sus4": "sus4", "5": "5"}
    out = []
    for i, (s, a, b) in enumerate(chords):
        root = s[:2] if s[1:2] in ("#", "b") else s[0]
        out.append({"chord_id": f"c{i + 1}", "symbol": s, "root": root, "quality": q[s[len(root):]], "start_sec": a,
                    "end_sec": b, "confidence": 0.9, "source": "t"})
    return Track.model_validate({"track_id": "t", "role": role, "instrument": "x", "provenance": "live_capture",
                                 "chords": out}, strict=False)


SONG = track(("C", 0, 2), ("Am7", 2, 4), ("F", 4, 6), ("G7", 6, 8))


def test_a_clean_take_and_sevenths_left_out():
    r = score_chords(SONG, track(("C", 0, 2.03), ("Am", 2.03, 3.97), ("F", 3.97, 6.02), ("G", 6.02, 8)), end_sec=8)
    s = r["summary"]
    assert s["matched"] == 4 and s["missed"] == s["extra"] == 0 and s["composite_score"] > 95
    assert s["exact"] == 2  # C and F; the sevenths weren't heard
    assert [round(n["timing_offset_ms"]) for n in r["notes"] if "timing_offset_ms" in n] == [30, -30, 20]


def test_wrong_chord_late_change_and_silence():
    r = score_chords(SONG, track(("C", 0, 2.6), ("Am", 2.6, 4), ("Dm", 4, 6)), end_sec=8)
    assert [n["status"] for n in r["notes"]] == ["matched", "matched", "missed", "missed"]
    assert r["notes"][2]["heard"] == "Dm" and "heard" not in r["notes"][3]
    assert r["summary"]["extra"] == 1 and r["summary"]["note_accuracy"] == pytest.approx(3.4 / 8)
    assert score_chords(SONG, track(), end_sec=8)["summary"]["composite_score"] == 0


def test_stopped_early_and_looped():
    assert score_chords(SONG, track(("C", 0, 2), ("Am", 2, 3)), end_sec=3)["summary"]["reference_notes"] == 2
    r = score_chords(SONG, track(("Am", 2, 4), ("F", 4, 6), ("Am", 6, 8), ("F", 8, 10)), loop=(2, 6), end_sec=10)
    assert [n["ref_note_id"] for n in r["notes"]] == ["c2#1", "c3#1", "c2#2", "c3#2"]
    assert r["summary"]["matched"] == 4 and r["summary"]["composite_score"] == pytest.approx(100)


def test_names_for_the_same_notes():
    def right(ref, take):
        return score_chords(track((ref, 0, 2)), track((take, 0, 2)), end_sec=2)["summary"]["matched"] == 1
    assert right("Dsus2", "Asus4") and right("Bb", "A#") and right("E5", "Em") and right("E5", "E")
    assert not right("C", "Cm") and not right("C", "Am") and not right("Em", "E5")


def test_needs_a_chord_lane():
    with pytest.raises(ValueError, match="no chords"):
        score_chords(track(), track(("C", 0, 2)))
