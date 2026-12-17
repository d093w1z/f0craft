"""Phase 9 exit gate (spec §9, P9): song study and arrangement editor.

1. Every edit saved through PATCH validates as UMDS and marks the track human_verified. The
   edits are the ones the UI's editor makes (ui/src/Arrangement.tsx), sent the way it sends them:
   a note moved up a semitone, one moved later, one deleted, one added, a chord and a section
   added. Notes nobody touched keep their source and confidence. Edits that would break the
   schema are refused and change nothing.
2. Edited tracks score and drive lessons with no further changes: a take of the edited part
   scores 100% against it, and a lesson whose drill uses the added note (not in the original
   part) passes the tutor's verifier, because that note is now in the reference.

    pytest experiments/09-song-editor -s
"""

from __future__ import annotations

import json
import sys
import tempfile
from pathlib import Path

from fastapi.testclient import TestClient

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT), str(ROOT / "experiments/06-practice-loop")]
from api.main import create_app  # noqa: E402
from core.tutor.lesson import make_lesson  # noqa: E402
from test_practice_loop_gate import make_song  # noqa: E402

EDITED = {"source": "human_edit", "confidence": 1.0}
# A drill over the added B-flat (3 draw, half-step bend): only valid once the edit is saved.
ANSWER = {"feedback": "Good. Now the new passing note.",
          "drills": [{"title": "Passing note", "instructions": "Slowly.",
                      "notes": [{"note": "C5", "tab": "4", "beats": 1}, {"note": "Bb4", "tab": "-3'", "beats": 1},
                                {"note": "A4", "tab": "-3''", "beats": 2}]}]}


def scripted_tutor(doc, ref, report, inst, difficulty, track_prefix):
    return make_lesson(doc, ref, report, inst, difficulty, chat=lambda m, s, model=None: json.dumps(ANSWER),
                       model="scripted", track_prefix=track_prefix)


def edits(track: dict) -> dict:
    """What the editor sends after six edits."""
    notes = [dict(n) for n in track["notes"]]
    notes[0] |= {"pitch_midi": notes[0]["pitch_midi"] + 1, "cents_offset": 0, "pitch_contour": None,
                 "instrument_meta": None} | EDITED
    notes[1] |= {"start_sec": round(notes[1]["start_sec"] + 0.25, 3)} | EDITED
    del notes[2]
    notes.append({"note_id": "n_edit_1", "pitch_midi": 70, "start_sec": 9.5, "duration_sec": 0.5, "cents_offset": 0,
                  "velocity": 90, "pitch_contour": None, "instrument_meta": None} | EDITED)
    notes.sort(key=lambda n: n["start_sec"])
    chords = track["chords"] + [{"chord_id": "ch_edit_1", "symbol": "Am7", "root": "A", "quality": "min7", "bass": None,
                                 "start_sec": 1.0, "end_sec": 3.0, "alternatives": []} | EDITED]
    sections = track["sections"] + [{"section_id": "s_edit_1", "label": "Verse", "start_sec": 0.0, "end_sec": 12.0} | EDITED]
    return {"notes": notes, "chords": chords, "sections": sections}


def measure() -> dict:
    res: dict = {}
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        c = TestClient(create_app(tmp / "data", tutor=scripted_tutor), base_url="http://localhost")
        _, mid, _ = make_song(tmp)
        with mid.open("rb") as f:
            song = c.post("/api/v1/songs/import", files={"file": ("tune.mid", f)}).json()["song_id"]
        url = lambda t: f"/api/v1/songs/{song}/tracks/{t}"  # noqa: E731
        before = c.get(f"/api/v1/songs/{song}").json()["tracks"][0]
        tid = before["track_id"]

        # Refused edits change nothing.
        bad = [{"notes": [before["notes"][0] | {"pitch_midi": 200}]},
               {"chords": [{"chord_id": "x", "symbol": "H7", "root": "H", "quality": "7", "start_sec": 0, "end_sec": 1,
                            **EDITED}]},
               {"notes": before["notes"] + [before["notes"][0]]},  # duplicate note id
               {"provenance": "algorithmic"}]
        res["refused"] = [c.patch(url(tid), json=b).status_code for b in bad]
        res["unchanged_after_refusals"] = c.get(f"/api/v1/songs/{song}").json()["tracks"][0] == before

        body = edits(before)
        r = c.patch(url(tid), json=body)
        res["patch_status"] = r.status_code
        after = c.get(f"/api/v1/songs/{song}").json()["tracks"][0]
        res["provenance"] = after["provenance"]
        res["stored_as_sent"] = after["notes"] == body["notes"] and [x["chord_id"] for x in after["chords"]] == \
            [x["chord_id"] for x in body["chords"]] and after["sections"][-1]["label"] == "Verse"
        orig = {n["note_id"]: n for n in before["notes"]}
        untouched = [n for n in after["notes"] if n["note_id"] in orig and n == orig[n["note_id"]]]
        res["untouched_kept"] = all(n["source"] == orig[n["note_id"]]["source"] for n in untouched) and len(untouched) == 9
        res["edited_marked"] = sorted(n["note_id"] for n in after["notes"] if n["source"] == "human_edit")

        # A take that plays the edited part exactly.
        take = {"track_id": "user_take", "role": "user_take", "instrument": "harmonica_diatonic_C",
                "provenance": "live_capture", "notes": [n | {"source": "mic_yinfft", "confidence": 0.9} for n in after["notes"]]}
        s = c.post("/api/v1/sessions", json={"song_id": song, "reference_track_id": tid, "instrument": "harmonica",
                                             "user_take": take}).json()
        res["note_accuracy"] = s["summary"]["note_accuracy"]
        lesson = c.post("/api/v1/tutor/lesson", json={"session_id": s["session_id"], "instrument": "harmonica", "key": "C"})
        res["lesson_status"] = lesson.status_code
        if lesson.status_code == 201:
            L = lesson.json()
            res["lesson_tabs"] = [d["notation"] for d in L["drills"]]
            res["drills_rejected"] = L["verification"]["drills_rejected"]
    return res


def gate(r: dict) -> list[str]:
    f = []
    if r["refused"] != [422, 422, 422, 422] or not r["unchanged_after_refusals"]:
        f.append(f"bad edits: statuses {r['refused']}, track unchanged: {r['unchanged_after_refusals']}")
    if r["patch_status"] != 200 or r["provenance"] != "human_verified" or not r["stored_as_sent"]:
        f.append(f"edit not saved as sent: {r['patch_status']} {r['provenance']} {r['stored_as_sent']}")
    if not r["untouched_kept"] or len(r["edited_marked"]) != 3:
        f.append(f"edit marks wrong: untouched kept {r['untouched_kept']}, edited {r['edited_marked']}")
    if r["note_accuracy"] != 1.0:
        f.append(f"take of the edited part scored {r['note_accuracy']}")
    if r["lesson_status"] != 201 or r.get("drills_rejected") != 0 or "−3'" not in " ".join(r.get("lesson_tabs", [])).replace("-", "−"):
        f.append(f"lesson over the edited part: {r['lesson_status']} {r.get('lesson_tabs')} rejected {r.get('drills_rejected')}")
    return f


def test_phase9_gate():
    r = measure()
    print(json.dumps(r, indent=1))
    assert not gate(r), gate(r)


if __name__ == "__main__":
    r = measure()
    print(json.dumps(r, indent=1))
    fails = gate(r)
    print("\nP9 GATE:", "PASS" if not fails else "FAIL\n  " + "\n  ".join(fails))
    sys.exit(1 if fails else 0)
