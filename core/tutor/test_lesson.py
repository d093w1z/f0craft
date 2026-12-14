import json

from core.schema.umds import Track, UMDSDocument
from core.tutor.lesson import build_prompt, make_lesson, parse_note

# Reference: C4 D4 E4 F4 G4 A4 (A4 = -3'' on a C harp)
REF = Track.model_validate({"track_id": "ref", "role": "melody", "instrument": "x", "provenance": "human_verified",
                            "notes": [{"note_id": f"n{i}", "pitch_midi": p, "cents_offset": 0, "start_sec": i * 0.5,
                                       "duration_sec": 0.4, "confidence": 1, "source": "t"}
                                      for i, p in enumerate([60, 62, 64, 65, 67, 69])]}, strict=False)
DOC = UMDSDocument.model_validate({"schema_version": "1.0.0", "generator": "t", "song_id": "8f0c2d3e-1a4b-4c5d-9e6f-7a8b9c0d1e2f",
                                   "metadata": {"title": "Scale", "duration_sec": 3, "source_type": "midi_file", "sample_rate": 48000},
                                   "global_analysis": {"tempo": {"bpm": 100, "confidence": 1, "source": "t"}},
                                   "tracks": [REF.model_dump()]}, strict=False)
REPORT = {"tolerance_ms": 75, "summary": {"matched": 5, "reference_notes": 6, "extra": 0,
                                          "timing_ms": {"mean": 30.0, "std": 10.0}, "intonation": None},
          "notes": [{"ref_note_id": "n5", "status": "missed"}] +
                   [{"ref_note_id": f"n{i}", "status": "matched", "timing_offset_ms": 30} for i in range(5)]}


def answer(*drills, feedback="Good."):
    return json.dumps({"feedback": feedback, "drills": [
        {"title": f"d{i}", "instructions": "play", "notes": [{"note": n, "tab": t, "beats": 1} for n, t in d]}
        for i, d in enumerate(drills)]})


class Scripted:
    def __init__(self, *answers):
        self.answers, self.calls = list(answers), []

    def __call__(self, messages, schema, model=None):
        self.calls.append(messages[-1]["content"])
        return self.answers.pop(0)


def test_prompt_is_grounded():
    messages, phrase = build_prompt(DOC, REF, REPORT, "C", 2)
    text = messages[1]["content"]
    assert "A4 (tab -3'')" in text and "missed" in text and "30 ms late" in text
    assert "  E4: 2" in text and "C#4: -1'" in text  # full layout
    assert "Use only these notes: C4, D4, E4, F4, G4, A4" in text


def test_correct_first_time():
    chat = Scripted(answer([("G4", "-2"), ("A4", "-3''")]))
    lesson = make_lesson(DOC, REF, REPORT, chat=chat, model="m")
    v = lesson["verification"]
    assert v["attempts"] == 1 and v["first_attempt_correct"] == v["first_attempt_tabs"] == 2
    notes = lesson["drills"][0]["track"]["notes"]
    assert [(n["pitch_midi"], n["instrument_meta"]["hole"], n["instrument_meta"]["bend_semitones"]) for n in notes] == [(67, 2, 0), (69, 3, -2)]
    assert lesson["drills"][0]["tempo_bpm"] == 70  # 100 BPM x (0.5 + 0.1 x 2)


def test_wrong_tab_is_sent_back_and_fixed():
    chat = Scripted(answer([("A4", "-3")]), answer([("A4", "-3''")]))
    lesson = make_lesson(DOC, REF, REPORT, chat=chat)
    assert "-3 plays B4, not A4 (use -3'')" in chat.calls[1]
    v = lesson["verification"]
    assert v["attempts"] == 2 and v["first_attempt_correct"] == 0 and v["tabs_delivered"] == 1


def test_unfixable_drills_never_ship():
    bad = answer([("B4", "-3")], [("E4", "2")])  # B4 isn't in the song; second drill is fine
    lesson = make_lesson(DOC, REF, REPORT, chat=Scripted(bad, bad, bad))
    assert len(lesson["drills"]) == 1 and lesson["drills"][0]["tabs"] == "2"
    assert lesson["verification"]["drills_rejected"] == 1 and lesson["verification"]["attempts"] == 3


def test_parse_note():
    assert parse_note("E4") == 64 and parse_note("C#5") == 73 and parse_note("Bb3") == 58 and parse_note("H2") is None
