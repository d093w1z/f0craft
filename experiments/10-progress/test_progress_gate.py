"""Phase 10 exit gate (spec §9, P10): score history and progressive difficulty.

1. Difficulty steps up after three sessions >= 85 and down after three < 50. Takes of the P5
   tune are scored through the API, which grades them: a whole take scores 100, half the notes
   about 83, and every note a semitone off 0. The sequence climbs, is held by a broken run, and
   falls past the floor. After every session the API's level must equal core.progress run over
   the database's own rows. Drill sessions in between must not move it.
2. History matches the stored sessions exactly: GET /progress lists every session of the song,
   oldest first, with the scores, ids and times read straight from f0craft.sqlite.
3. A lesson asked for without a difficulty is written at the song's current level.

    pytest experiments/10-progress -s
"""

from __future__ import annotations

import json
import sqlite3
import sys
import tempfile
from pathlib import Path

from fastapi.testclient import TestClient

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT), str(ROOT / "experiments/06-practice-loop")]
from api.main import create_app  # noqa: E402
from core import progress  # noqa: E402
from test_practice_loop_gate import make_song  # noqa: E402

asked: list[int] = []


def tutor(doc, ref, report, inst, difficulty, track_prefix):
    asked.append(difficulty)
    note = dict(ref.notes[0].model_dump(mode="json"), note_id="d1")
    return {"feedback": "ok", "focus": [], "model": "fake", "instrument": {"kind": inst.kind},
            "drills": [{"title": "d", "instructions": "", "notation": "", "tempo_bpm": 90,
                        "track": {"track_id": f"{track_prefix}_1", "role": "melody", "instrument": inst.name,
                                  "provenance": "algorithmic", "notes": [note]}}],
            "verification": {"attempts": 1, "first_attempt_notes": 1, "first_attempt_correct": 1,
                             "drills_rejected": 0, "notes_delivered": 1}}


# good = the whole part, mid = 6 of 12 notes, bad = every note a semitone off: expected levels after each.
SEQUENCE = [("good", 2), ("good", 2), ("good", 3), ("drill", 3), ("good", 3), ("mid", 3), ("good", 3),
            ("good", 3), ("good", 4), ("good", 4), ("bad", 4), ("bad", 4), ("drill", 4), ("bad", 3),
            ("bad", 3), ("bad", 3), ("bad", 2), ("bad", 2), ("bad", 2), ("bad", 1), ("bad", 1), ("bad", 1), ("bad", 1)]


def measure() -> dict:
    res: dict = {"steps": []}
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        c = TestClient(create_app(tmp / "data", tutor=tutor), base_url="http://localhost")
        _, mid, _ = make_song(tmp)
        with mid.open("rb") as f:
            song = c.post("/api/v1/songs/import", files={"file": ("tune.mid", f)}).json()["song_id"]
        ref = c.get(f"/api/v1/songs/{song}").json()["tracks"][0]
        wrong = [n | {"pitch_midi": n["pitch_midi"] + 1} for n in ref["notes"]]
        # The take the first lesson (and its drill) comes from: a bad one, so the climb starts from scratch.
        first = c.post("/api/v1/sessions", json={"song_id": song, "reference_track_id": ref["track_id"],
                                                 "user_take": take(wrong), "end_sec": 12.0}).json()
        drill = c.post("/api/v1/tutor/lesson", json={"session_id": first["session_id"], "instrument": "keyboard",
                                                     "difficulty_level": 2}).json()["drills"][0]["track"]
        db = sqlite3.connect(f"file:{tmp / 'data/f0craft.sqlite'}?mode=ro", uri=True)

        for kind, want in SEQUENCE:
            notes = {"good": ref["notes"], "mid": ref["notes"][::2], "bad": wrong, "drill": drill["notes"]}[kind]
            rid = drill["track_id"] if kind == "drill" else ref["track_id"]
            s = c.post("/api/v1/sessions", json={"song_id": song, "reference_track_id": rid, "user_take": take(notes),
                                                 "end_sec": 12.0 if kind != "drill" else None}).json()
            p = c.get("/api/v1/progress", params={"song_id": song}).json()
            rows = db.execute("SELECT session_id, composite_score, created_at, reference_track_id FROM practice_sessions"
                              " WHERE song_id=? ORDER BY created_at, rowid", (song,)).fetchall()
            expect = progress.difficulty([r[1] for r in rows if not r[3].startswith("drill_")])["level"]
            res["steps"].append({"kind": kind, "score": s["summary"]["composite_score"], "level": p["difficulty"]["level"],
                                 "core_level": expect, "want": want,
                                 "history_exact": [(h["session_id"], h["composite_score"], h["created_at"]) for h in p["sessions"]]
                                 == [(r[0], r[1], r[2]) for r in rows]})
        last = c.post("/api/v1/tutor/lesson", json={"session_id": s["session_id"], "instrument": "keyboard"}).json()
        res["lesson_level"] = last["difficulty_level"]
        res["tutor_asked"] = asked[-1]
        res["final_level"] = res["steps"][-1]["level"]
        res["sessions"] = len(rows)
    return res


def take(notes: list[dict]) -> dict:
    return {"track_id": "user_take", "role": "user_take", "instrument": "piano", "provenance": "live_capture",
            "notes": [n | {"source": "usb_midi", "confidence": 1.0} for n in notes]}


def gate(r: dict) -> list[str]:
    f = []
    for i, st in enumerate(r["steps"]):
        if st["level"] != st["want"] or st["level"] != st["core_level"] or not st["history_exact"]:
            f.append(f"step {i + 1} ({st['kind']}, score {st['score']}): level {st['level']}, core {st['core_level']},"
                     f" expected {st['want']}, history exact {st['history_exact']}")
    if not (r["lesson_level"] == r["tutor_asked"] == r["final_level"]):
        f.append(f"lesson written at {r['tutor_asked']} (reported {r['lesson_level']}), level is {r['final_level']}")
    return f


def test_phase10_gate():
    r = measure()
    print(json.dumps({k: v for k, v in r.items() if k != "steps"}, indent=1))
    for st in r["steps"]:
        print(st)
    assert not gate(r), gate(r)


if __name__ == "__main__":
    r = measure()
    for st in r["steps"]:
        print(st)
    print({k: v for k, v in r.items() if k != "steps"})
    fails = gate(r)
    print("\nP10 GATE:", "PASS" if not fails else "FAIL\n  " + "\n  ".join(fails))
    sys.exit(1 if fails else 0)
