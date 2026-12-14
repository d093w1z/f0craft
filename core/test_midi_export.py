"""UMDS -> MIDI: notes come back where they were, pitch curves only on one-note-at-a-time parts."""

import mido
import pytest

from core.midi_file import midi_from_document, tracks_from_midi
from core.schema.umds import UMDSDocument


def note(i, pitch, start, dur, contour=None, cents=0.0):
    return {"note_id": f"n{i}", "pitch_midi": pitch, "cents_offset": cents, "start_sec": start, "duration_sec": dur,
            "velocity": 80, "confidence": 0.5, "source": "t", "pitch_contour": contour}


def doc():
    up = [{"t_offset_sec": k * 0.1, "cents": c, "freq_hz": 440.0} for k, c in enumerate((0, 50, 100, 150))]
    return UMDSDocument.model_validate({
        "schema_version": "1.0.0", "generator": "t", "song_id": "00000000-0000-4000-8000-000000000001",
        "metadata": {"title": "Song", "duration_sec": 4, "source_type": "audio_file", "sample_rate": 44100},
        "global_analysis": {"tempo": {"bpm": 90, "confidence": 0.5, "source": "t"},
                            "time_signature": {"numerator": 3, "denominator": 4, "confidence": 0.5, "source": "t"}},
        "tracks": [
            {"track_id": "mix", "role": "chords", "instrument": "full_mix", "provenance": "algorithmic",
             "sections": [{"section_id": "s1", "label": "verse", "start_sec": 0, "end_sec": 4, "confidence": 0.5, "source": "t"}],
             "chords": [{"chord_id": "c1", "symbol": "Am", "root": "A", "quality": "min", "start_sec": 0, "end_sec": 4,
                         "confidence": 0.5, "source": "t"}]},
            {"track_id": "voice", "role": "melody", "instrument": "vocals", "provenance": "algorithmic",
             "notes": [note(1, 60, 0.5, 0.4, up), note(2, 64, 1.0, 0.5, cents=-20)]},
            {"track_id": "keys", "role": "melody", "instrument": "other", "provenance": "algorithmic",
             "notes": [note(1, 60, 0.0, 1.0, up), note(2, 64, 0.0, 1.0), note(3, 67, 2.0, 1.0)]},
            {"track_id": "drill_1", "role": "melody", "instrument": "harmonica", "provenance": "algorithmic",
             "notes": [note(1, 60, 0.0, 1.0)]},
        ]}, strict=False)


def test_midi_export(tmp_path):
    mid = midi_from_document(doc())
    path = tmp_path / "song.mid"
    mid.save(path)
    tracks, info = tracks_from_midi(path)
    assert info["bpm"] == pytest.approx(90) and info["time_signature"] == (3, 4)
    got = {t.track_id: [(n.pitch_midi, round(n.start_sec, 3), round(n.duration_sec, 3)) for n in t.notes] for t in tracks}
    assert got == {"midi_ch1": [(60, 0.5, 0.4), (64, 1.0, 0.5)], "midi_ch2": [(60, 0.0, 1.0), (64, 0.0, 1.0), (67, 2.0, 1.0)]}

    by_name = {t[0].name: t for t in mid.tracks}
    assert [m.text for m in by_name["Song"] if m.type in ("marker", "text")] == ["verse", "Am"]
    bends = [m.pitch for m in by_name["vocals (voice)"] if m.type == "pitchwheel"]
    assert bends == [0, 341, 683, 1024, -137]  # the slide up 150 cents at ±12 semitones, then -20 cents
    assert not [m for m in by_name["other (keys)"] if m.type == "pitchwheel"]  # chords: no bends
    assert "harmonica (drill_1)" not in by_name and len(mid.tracks) == 3

    midi_from_document(doc(), ["keys"]).save(path)  # just the parts asked for
    assert len(mido.MidiFile(path).tracks) == 2 and len(tracks_from_midi(path)[0][0].notes) == 3
