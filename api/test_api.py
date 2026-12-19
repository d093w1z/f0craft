"""API round trips on a temporary database. Audio analysis and the tutor are stubbed here (the
real ones have their own gates): these tests cover storage, validation and the session flow."""

import json
import wave
import sqlite3
import time
from contextlib import closing
from pathlib import Path

import mido
import pytest
from fastapi.testclient import TestClient

from api import db
from api.main import create_app
from core.midi_file import tracks_from_midi

ROOT = Path(__file__).resolve().parents[1]
SPEC_EXAMPLE = ROOT / "test-data/umds/spec_example.f0c"


def fake_tutor(doc, reference, report, inst, difficulty, track_prefix):
    """One drill: the reference's first two notes, as the real tutor would build it."""
    track = reference.model_copy(update={"track_id": f"{track_prefix}_1", "notes": reference.notes[:2]})
    return {"feedback": f"{len(report['notes'])} notes on {inst.label}", "instrument": {"kind": inst.kind},
            "drills": [{"title": "t", "track": json.loads(track.model_dump_json())}]}


@pytest.fixture
def client(tmp_path):
    return TestClient(create_app(tmp_path, tutor=fake_tutor), base_url="http://localhost"), tmp_path


def write_midi(path: Path, notes: list[tuple[int, float]], bpm: float = 120):
    mid = mido.MidiFile(ticks_per_beat=480)
    tr = mido.MidiTrack()
    mid.tracks.append(tr)
    tr.append(mido.MetaMessage("set_tempo", tempo=mido.bpm2tempo(bpm)))
    events = sorted([(t, "on", p) for p, t in notes] + [(t + 0.4, "off", p) for p, t in notes])
    last = 0
    for t, kind, p in events:
        tick = round(t * bpm / 60 * 480)
        tr.append(mido.Message("note_on", note=p, velocity=90 if kind == "on" else 0, time=tick - last))
        last = tick
    mid.save(path)


MELODY = [(60, 0.5), (62, 1.0), (64, 1.5), (65, 2.0), (67, 2.5)]


def take(notes):
    return {"track_id": "user_take", "role": "user_take", "instrument": "midi_keyboard", "provenance": "live_capture",
            "algorithm": "usb_midi",
            "notes": [{"note_id": f"n{i}", "pitch_midi": p, "cents_offset": 0, "start_sec": t, "duration_sec": 0.4,
                       "velocity": 90, "confidence": 1, "source": "usb_midi"} for i, (p, t) in enumerate(notes)]}


def test_practice_loop_is_saved(client):
    api, tmp = client
    mid = tmp / "tune.mid"
    write_midi(mid, MELODY)
    with mid.open("rb") as f:
        r = api.post("/api/v1/songs/import", files={"file": ("tune.mid", f)}, data={"title": "Tune"})
    assert r.status_code == 201, r.text
    song_id = r.json()["song_id"]
    doc = api.get(f"/api/v1/songs/{song_id}").json()
    assert doc["metadata"]["title"] == "Tune" and doc["global_analysis"]["tempo"]["bpm"] == pytest.approx(120)
    ref = doc["tracks"][0]
    assert ref["track_id"] == "midi_ch1" and len(ref["notes"]) == 5 and ref["provenance"] == "human_verified"

    played = [(p, t + 0.02) for p, t in MELODY[:4]]  # 20 ms late, last note missed
    r = api.post("/api/v1/sessions", json={"song_id": song_id, "reference_track_id": "midi_ch1", "user_take": take(played),
                                           "loop_start_sec": 0, "loop_end_sec": 3.0, "end_sec": 3.0})
    assert r.status_code == 201, r.text
    sess = r.json()
    assert sess["summary"]["matched"] == 4 and sess["summary"]["missed"] == 1
    rep = api.get(f"/api/v1/sessions/{sess['session_id']}/report").json()
    assert rep["report"]["summary"]["timing_ms"]["mean"] == pytest.approx(20, abs=0.5)

    assert sess["report"]["notes"][-1]["status"] == "missed"

    r = api.post("/api/v1/tutor/lesson", json={"session_id": sess["session_id"], "instrument": "guitar"})
    assert r.status_code == 201 and r.json()["feedback"] == "5 notes on guitar in standard tuning"
    lesson = r.json()
    assert api.get(f"/api/v1/lessons/{lesson['lesson_id']}").json()["session_id"] == sess["session_id"]
    drill_id = lesson["drills"][0]["track"]["track_id"]
    assert api.post("/api/v1/tutor/lesson", json={"session_id": sess["session_id"], "instrument": "banjo"}).status_code == 422

    # A drill is a track of the song: it can be the reference of the next take.
    r = api.post("/api/v1/sessions", json={"song_id": song_id, "reference_track_id": drill_id, "user_take": take(MELODY[:2])})
    assert r.status_code == 201 and r.json()["summary"]["matched"] == 2
    listed = api.get("/api/v1/sessions", params={"song_id": song_id}).json()
    assert [x["reference_track_id"] for x in listed] == [drill_id, "midi_ch1"]
    assert listed[1]["lesson_id"] == lesson["lesson_id"] and listed[0]["lesson_id"] is None

    c = sqlite3.connect(tmp / "f0craft.sqlite")
    assert c.execute("PRAGMA journal_mode").fetchone()[0] == "wal"
    counts = {t: c.execute(f"SELECT count(*) FROM {t}").fetchone()[0] for t in ("songs", "tracks", "practice_sessions", "lessons")}
    assert counts == {"songs": 1, "tracks": 4, "practice_sessions": 2, "lessons": 1}  # reference, drill, two takes


def test_umds_import_patch_and_attach_midi(client):
    api, tmp = client
    with SPEC_EXAMPLE.open("rb") as f:
        song_id = api.post("/api/v1/songs/import", files={"file": ("x.f0c", f)}).json()["song_id"]
    doc = api.get(f"/api/v1/songs/{song_id}").json()
    tid = doc["tracks"][0]["track_id"]
    notes = doc["tracks"][0]["notes"]
    fixed = [notes[0] | {"pitch_midi": notes[0]["pitch_midi"] + 1}] + notes[1:]
    r = api.patch(f"/api/v1/songs/{song_id}/tracks/{tid}", json={"notes": fixed})
    assert r.status_code == 200 and r.json()["provenance"] == "human_verified"
    assert api.patch(f"/api/v1/songs/{song_id}/tracks/{tid}", json={"role": "chords"}).status_code == 422
    bad = [notes[0] | {"pitch_midi": 200}]
    assert api.patch(f"/api/v1/songs/{song_id}/tracks/{tid}", json={"notes": bad}).status_code == 422

    mid = tmp / "melody.mid"
    write_midi(mid, MELODY)
    with mid.open("rb") as f:
        r = api.post("/api/v1/songs/import", files={"file": ("melody.mid", f)}, data={"song_id": song_id})
    assert r.status_code == 201 and len(r.json()["track_ids"]) == 1
    assert len(api.get(f"/api/v1/songs/{song_id}").json()["tracks"]) == len(doc["tracks"]) + 1


def test_rejects_bad_uploads(client):
    api, _ = client
    for name, body in (("a.musicxml", b"<x/>"), ("a.xml", b"no"), ("a.mxl", b"PK no")):
        r = api.post("/api/v1/songs/import", files={"file": (name, body)})
        assert r.status_code == 422 and "not" in r.json()["detail"]
    assert api.post("/api/v1/songs/import", files={"file": ("a.exe", b"MZ")}).status_code == 415
    assert api.post("/api/v1/songs/import", files={"file": ("a.f0c", b"{}")}).status_code == 422


def test_musicxml_import(client):
    api, _ = client
    xml = (b'<score-partwise><work><work-title>Air</work-title></work><part-list><score-part id="P1"><part-name>Flute'
           b'</part-name></score-part></part-list><part id="P1"><measure number="1"><note><pitch><step>A</step>'
           b'<octave>4</octave></pitch><duration>4</duration></note></measure></part></score-partwise>')
    song_id = api.post("/api/v1/songs/import", files={"file": ("x.musicxml", xml)}).json()["song_id"]
    doc = api.get(f"/api/v1/songs/{song_id}").json()
    assert doc["metadata"]["title"] == "Air" and doc["metadata"]["source_type"] == "musicxml"
    flute = next(t for t in doc["tracks"] if t["track_id"] == "Flute")
    assert [n["pitch_midi"] for n in flute["notes"]] == [69]
    assert api.get(f"/api/v1/songs/{song_id}/export.mid").status_code == 200
    named = api.post("/api/v1/songs/import", files={"file": ("x.xml", xml)}, data={"title": "Mine"}).json()["song_id"]
    assert api.get(f"/api/v1/songs/{named}").json()["metadata"]["title"] == "Mine"


def test_parts_stay_in_the_files_order(client):
    api, _ = client
    note = b'<measure><note><pitch><step>A</step><octave>4</octave></pitch><duration>4</duration></note></measure>'
    xml = (b'<score-partwise><part-list><score-part id="a"><part-name>Flute</part-name></score-part><score-part id="b">'
           b'<part-name>Cello</part-name></score-part></part-list><part id="a">' + note + b'</part><part id="b">' + note
           + b'</part></score-partwise>')
    song_id = api.post("/api/v1/songs/import", files={"file": ("x.musicxml", xml)}).json()["song_id"]
    assert [t["track_id"] for t in api.get("/api/v1/songs").json()[0]["tracks"]] == ["score", "Flute", "Cello"]
    assert [t["track_id"] for t in api.get(f"/api/v1/songs/{song_id}").json()["tracks"]] == ["score", "Flute", "Cello"]


def test_chord_take_is_scored_against_the_songs_lane(client):
    api, tmp = client
    h = b'<harmony><root><root-step>%s</root-step></root><kind>major</kind></harmony>'
    note = b'<note><pitch><step>C</step><octave>4</octave></pitch><duration>4</duration></note>'
    xml = (b'<score-partwise><part-list><score-part id="a"><part-name>Flute</part-name></score-part></part-list><part id="a">'
           b'<measure>' + h % b'C' + note + b'</measure><measure>' + h % b'G' + note + b'</measure></part></score-partwise>')
    song_id = api.post("/api/v1/songs/import", files={"file": ("x.musicxml", xml)}).json()["song_id"]
    chord = {"chord_id": "c1", "symbol": "C", "root": "C", "quality": "maj", "start_sec": 0, "end_sec": 2, "confidence": 1, "source": "t"}
    body = {"song_id": song_id, "reference_track_id": "Flute", "instrument": "chords", "end_sec": 4,
            "user_take": {"track_id": "user_take", "role": "user_take", "instrument": "chords", "provenance": "live_capture",
                          "chords": [chord]}}
    r = api.post("/api/v1/sessions", json=body)
    assert r.status_code == 201 and [n["status"] for n in r.json()["report"]["notes"]] == ["matched", "missed"]
    assert api.get("/api/v1/sessions", params={"song_id": song_id}).json()[0]["note_accuracy"] == 0.5
    assert api.post("/api/v1/sessions", json=body | {"mode": "dtw_practice"}).status_code == 422
    assert api.post("/api/v1/tutor/lesson", json={"session_id": r.json()["session_id"]}).status_code == 422
    import mido
    (tmp / "o.mid").write_bytes(api.get(f"/api/v1/songs/{song_id}/export.mid").content)
    assert [m.text for m in mido.MidiFile(tmp / "o.mid").tracks[0] if m.type == "text"] == ["C", "G"]  # not the take's

    mid = tmp / "x.mid"
    write_midi(mid, MELODY)
    with mid.open("rb") as f:
        plain = api.post("/api/v1/songs/import", files={"file": ("x.mid", f)}).json()["song_id"]
    r = api.post("/api/v1/sessions", json=body | {"song_id": plain, "reference_track_id": "midi_ch1"})
    assert r.status_code == 422 and "no chords" in r.json()["detail"]


def test_audio_import_runs_as_a_job(client, monkeypatch):
    import threading

    api, tmp = client
    from core.schema.umds import load
    import core.analysis.pipeline as pipeline

    go = threading.Event()

    def analyze(path, report):
        report("separating", 0.3)
        go.wait(5)
        return load(SPEC_EXAMPLE)

    monkeypatch.setattr(pipeline, "analyze", analyze)
    r = api.post("/api/v1/songs/import", files={"file": ("song.wav", b"RIFF....")}, data={"title": "Renamed"})
    assert r.status_code == 202
    job_id = r.json()["job_id"]
    for _ in range(50):  # while it runs: its stage and progress, and it is listed as active
        job = api.get(f"/api/v1/jobs/{job_id}").json()
        if job["progress"] is not None:
            break
        time.sleep(0.05)
    assert (job["state"], job["stage"], job["progress"], job["filename"]) == ("running", "separating", 0.3, "song.wav")
    assert [j["job_id"] for j in api.get("/api/v1/jobs").json()] == [job_id]

    go.set()
    for _ in range(50):
        job = api.get(f"/api/v1/jobs/{job_id}").json()
        if job["state"] in ("done", "failed"):
            break
        time.sleep(0.05)
    assert job["state"] == "done", job
    assert api.get(f"/api/v1/songs/{job['song_id']}").json()["metadata"]["title"] == "Renamed"
    assert api.get("/api/v1/jobs").json() == []


def test_a_restart_fails_unfinished_imports(client):
    api, tmp = client
    with sqlite3.connect(tmp / "f0craft.sqlite") as c:
        c.execute("INSERT INTO import_jobs (job_id, filename, state, created_at) VALUES ('j', 'a.mp3', 'running', 'x')")
    assert [j["job_id"] for j in api.get("/api/v1/jobs").json()] == ["j"]
    restarted = TestClient(create_app(tmp, tutor=fake_tutor), base_url="http://localhost")
    assert restarted.get("/api/v1/jobs/j").json()["error"].startswith("Interrupted")
    assert restarted.get("/api/v1/jobs").json() == []


def test_calibration_store(client):
    api, _ = client
    body = {"device_uid": "Headset mic (USB):capture_MONO@48000/256", "device_name": "Headset mic (USB):capture_MONO",
            "sample_rate": 48000, "buffer_size": 256, "input_latency_offset_ms": 36.1}
    assert api.put("/api/v1/hardware/calibration", json=body).status_code == 200
    assert api.put("/api/v1/hardware/calibration", json=body | {"input_latency_offset_ms": 35.9}).status_code == 200
    got = api.get("/api/v1/hardware/calibration", params={"device_uid": body["device_uid"]}).json()
    assert got["input_latency_offset_ms"] == 35.9
    assert api.get("/api/v1/hardware/calibration", params={"device_uid": "nope"}).status_code == 404


def test_cors_only_for_localhost(client):
    api, _ = client
    ok = api.options("/api/v1/songs", headers={"Origin": "http://localhost:5173", "Access-Control-Request-Method": "GET"})
    assert ok.headers.get("access-control-allow-origin") == "http://localhost:5173"
    bad = api.options("/api/v1/songs", headers={"Origin": "https://evil.example", "Access-Control-Request-Method": "GET"})
    assert "access-control-allow-origin" not in bad.headers


def test_title_defaults_to_the_uploaded_name(client):
    api, tmp = client
    mid = tmp / "x.mid"
    write_midi(mid, MELODY)
    with mid.open("rb") as f:
        song_id = api.post("/api/v1/songs/import", files={"file": ("Blues in A.mid", f)}).json()["song_id"]
    assert api.get(f"/api/v1/songs/{song_id}").json()["metadata"]["title"] == "Blues in A"


def test_midi_export(client):
    api, tmp = client
    mid = tmp / "x.mid"
    write_midi(mid, MELODY)
    with mid.open("rb") as f:
        song_id = api.post("/api/v1/songs/import", files={"file": ("My song?.mid", f)}).json()["song_id"]
    r = api.get(f"/api/v1/songs/{song_id}/export.mid")
    assert r.status_code == 200 and r.headers["content-disposition"] == 'attachment; filename="My song.mid"'
    back = tmp / "back.mid"
    back.write_bytes(r.content)
    assert [n.pitch_midi for n in tracks_from_midi(back)[0][0].notes] == [p for p, _ in MELODY]
    assert api.get(f"/api/v1/songs/{song_id}/export.mid?tracks=nope").status_code == 422
    assert api.get("/api/v1/songs/nope/export.mid").status_code == 404


def test_peaks_follow_the_recording(client):
    import numpy as np
    import soundfile as sf

    from api import db
    from core.schema.umds import UMDSDocument

    c, tmp = client
    src = tmp / "half.wav"  # 1 s of silence, then 1 s of tone
    sf.write(src, np.r_[np.zeros(48000), 0.5 * np.sin(2 * np.pi * 440 * np.arange(48000) / 48000)], 48000)
    with sqlite3.connect(tmp / "f0craft.sqlite") as conn:
        conn.row_factory = sqlite3.Row
        song = db.put_document(conn, UMDSDocument.model_validate_json(SPEC_EXAMPLE.read_text()), str(src))
    p = c.get(f"/api/v1/songs/{song}/peaks").json()
    assert p["per_sec"] == 50 and len(p["peaks"]) == 100
    assert max(p["peaks"][:45]) < 0.01 and min(p["peaks"][55:]) > 0.9
    assert c.get(f"/api/v1/songs/{song}/peaks").json() == p  # from the cache
    assert c.get("/api/v1/songs/nope/peaks").status_code == 404


def test_cancel_an_import(client, monkeypatch):
    import threading

    api, tmp = client
    import core.analysis.pipeline as pipeline

    started, stop = threading.Event(), threading.Event()

    def analyze(path, report):
        report("separating", 0.1)
        started.set()
        stop.wait(5)
        report("separating", 0.2)  # raises once cancelled
        raise AssertionError("not cancelled")

    monkeypatch.setattr(pipeline, "analyze", analyze)
    job_id = api.post("/api/v1/songs/import", files={"file": ("song.wav", b"RIFF....")}).json()["job_id"]
    assert started.wait(5)
    assert api.post(f"/api/v1/jobs/{job_id}/cancel").status_code == 202
    stop.set()
    for _ in range(50):
        job = api.get(f"/api/v1/jobs/{job_id}").json()
        if job["state"] not in ("queued", "running"):
            break
        time.sleep(0.05)
    assert job["state"] == "cancelled" and job["song_id"] is None
    assert api.get("/api/v1/jobs").json() == []
    assert api.post(f"/api/v1/jobs/{job_id}/cancel").status_code == 409
    assert api.post("/api/v1/jobs/nope/cancel").status_code == 404


def test_a_take_sent_twice_is_stored_once(client):
    api, tmp = client
    write_midi(tmp / "m.mid", MELODY)
    with (tmp / "m.mid").open("rb") as f:
        song_id = api.post("/api/v1/songs/import", files={"file": ("m.mid", f)}).json()["song_id"]
    body = {"song_id": song_id, "reference_track_id": "midi_ch1", "user_take": take(MELODY),
            "take_id": "0b6f2a64-9d0c-4f7e-8a51-3f2f5d9c1e77"}
    first, again = (api.post("/api/v1/sessions", json=body) for _ in range(2))
    assert first.status_code == 201 and first.json() == again.json() and first.json()["session_id"] == body["take_id"]
    assert len(api.get(f"/api/v1/sessions?song_id={song_id}").json()) == 1


def test_sync_for_a_phone(client):
    api, tmp = client
    with SPEC_EXAMPLE.open("rb") as f:
        song_id = api.post("/api/v1/songs/import", files={"file": ("x.f0c", f)}).json()["song_id"]
        f.seek(0)
        r = api.post("/api/v1/songs/import", files={"file": ("x.f0c", f)})  # its answer was lost: sent again
    assert r.status_code == 201 and r.json()["song_id"] == song_id
    was = api.get("/api/v1/sync").json()
    assert [(s["song_id"], s["recording"]) for s in was["songs"]] == [(song_id, False)] and was["takes"] == was["jobs"] == []

    # A take in another key is judged by the part in that key, and keeps the time it was played.
    write_midi(tmp / "m.mid", MELODY)
    with (tmp / "m.mid").open("rb") as f:
        mid = api.post("/api/v1/songs/import", files={"file": ("m.mid", f)}).json()["song_id"]
    rev = {s["song_id"]: s["revision"] for s in api.get("/api/v1/sync").json()["songs"]}
    body = {"song_id": mid, "reference_track_id": "midi_ch1", "take_id": "6a3b9c1e-0000-4000-8000-000000000001",
            "user_take": take([(p + 14, t) for p, t in MELODY]), "transpose": 14, "played_at": "2026-12-01T18:30:00+05:30"}
    r = api.post("/api/v1/sessions", json=body)
    assert r.status_code == 201 and r.json()["summary"]["matched"] == 5, r.text
    assert api.get("/api/v1/sessions", params={"song_id": mid}).json()[0]["created_at"] == "2026-12-01T13:00:00+00:00"
    assert api.post("/api/v1/sessions", json=body | {"transpose": 72, "take_id": None}).status_code == 422
    now = api.get("/api/v1/sync").json()
    assert now["takes"] == [body["take_id"]]
    assert {s["song_id"]: s["revision"] for s in now["songs"]} == rev  # a take doesn't change the song
    notes = api.get(f"/api/v1/songs/{mid}", params={"takes": False}).json()["tracks"]
    assert [t["track_id"] for t in notes] == ["midi_ch1"]
    api.patch(f"/api/v1/songs/{mid}/tracks/midi_ch1", json={"notes": notes[0]["notes"][1:]})
    assert {s["song_id"]: s["revision"] for s in api.get("/api/v1/sync").json()["songs"]}[mid] != rev[mid]


def test_chords_in_another_key():
    from api.main import transposed
    from core.schema.umds import Track
    t = Track.model_validate({"track_id": "c", "role": "chords", "instrument": "x", "provenance": "algorithmic", "chords": [
        {"chord_id": "a", "symbol": "Am/G", "root": "A", "quality": "min", "bass": "G", "start_sec": 0.0, "end_sec": 1.0, "confidence": 1.0, "source": "x"}]})
    (c,) = transposed(t, 3).chords
    assert (c.root, c.bass, c.symbol) == ("C", "Bb", "Cm/Bb")


def test_exercises_are_for_the_part_as_it_was_played(tmp_path):
    from core.tutor.llm import Unavailable
    asked = []

    def tutor(doc, reference, report, inst, difficulty, track_prefix):
        asked.append([n.pitch_midi for n in reference.notes])
        if len(asked) > 1:
            raise Unavailable("no Ollama")
        return fake_tutor(doc, reference, report, inst, difficulty, track_prefix)
    api = TestClient(create_app(tmp_path, tutor=tutor), base_url="http://localhost")
    write_midi(tmp_path / "m.mid", MELODY)
    with (tmp_path / "m.mid").open("rb") as f:
        song = api.post("/api/v1/songs/import", files={"file": ("m.mid", f)}).json()["song_id"]
    rev = api.get("/api/v1/sync").json()["songs"]
    sid = api.post("/api/v1/sessions", json={"song_id": song, "reference_track_id": "midi_ch1", "transpose": 12,
                                             "user_take": take([(p + 12, t) for p, t in MELODY])}).json()["session_id"]
    r = api.post("/api/v1/tutor/lesson", json={"session_id": sid, "instrument": "guitar"})
    assert r.status_code == 201 and asked == [[p + 12 for p, _ in MELODY]]
    now = api.get("/api/v1/sync").json()
    assert now["lessons"] == [{"lesson_id": r.json()["lesson_id"], "song_id": song}] and now["songs"] == rev  # no new version of the song
    assert api.get(f"/api/v1/lessons/{r.json()['lesson_id']}").json()["song_id"] == song
    r = api.post("/api/v1/tutor/lesson", json={"session_id": sid, "instrument": "guitar"})
    assert r.status_code == 503 and r.json()["detail"] == "no Ollama"


def test_rename_and_remove(client, monkeypatch):
    api, tmp = client
    write_midi(tmp / "tune.mid", MELODY)
    ids = []
    for _ in range(2):
        with (tmp / "tune.mid").open("rb") as f:
            ids.append(api.post("/api/v1/songs/import", files={"file": ("tune.mid", f)}).json()["song_id"])
    song, other = ids
    rev = lambda: {s["song_id"]: (s["title"], s["revision"]) for s in api.get("/api/v1/sync").json()["songs"]}
    was = rev()
    assert api.patch(f"/api/v1/songs/{song}", json={"title": " "}).status_code == 422
    assert api.patch(f"/api/v1/songs/{song}", json={"title": " Ode "}).json()["title"] == "Ode"
    assert api.get(f"/api/v1/songs/{song}").json()["metadata"]["title"] == "Ode"
    assert rev()[song][0] == "Ode" and rev()[song][1] != was[song][1] and rev()[other] == was[other]  # phones fetch the new name

    body = {"song_id": song, "reference_track_id": "midi_ch1", "user_take": take(MELODY),
            "telemetry": {"instrument": {"kind": "guitar", "key": "C"}}}
    a, b = (api.post("/api/v1/sessions", json=body).json()["session_id"] for _ in range(2))
    lesson = api.post("/api/v1/tutor/lesson", json={"session_id": a, "instrument": "piano", "key": "C"}).json()
    drill = api.post("/api/v1/sessions", json=body | {"reference_track_id": lesson["drills"][0]["track"]["track_id"]}).json()["session_id"]
    api.post("/api/v1/tutor/lesson", json={"session_id": a, "instrument": "piano", "key": "C"})  # not practised
    assert api.patch(f"/api/v1/sessions/{b}", json={"title": "Good one"}).status_code == 200
    rows = {r["session_id"]: r for r in api.get(f"/api/v1/sessions?song_id={song}").json()}
    assert (rows[b]["title"], rows[b]["instrument"], rows[b]["playback_rate"], rows[a]["title"]) == ("Good one", "guitar", 1, None)
    assert api.delete(f"/api/v1/sessions/{a}").status_code == 200 and api.delete(f"/api/v1/sessions/{a}").status_code == 404
    left = {t["track_id"] for t in api.get(f"/api/v1/songs/{song}").json()["tracks"]}
    assert left == {"midi_ch1", f"take_{b[:8]}", f"take_{drill[:8]}", lesson["drills"][0]["track"]["track_id"]}

    recording = tmp / "files" / "x.wav"
    recording.write_bytes(b"x")
    with closing(db.connect(tmp / "f0craft.sqlite")) as c:
        c.execute("UPDATE songs SET audio_path=?", (str(recording),))
    f0c = api.get(f"/api/v1/songs/{song}", params={"takes": False}).content
    assert api.delete(f"/api/v1/songs/{song}").status_code == 200 and recording.exists()  # the other song uses it
    assert api.delete(f"/api/v1/songs/{other}").status_code == 200 and not recording.exists()
    now = api.get("/api/v1/sync").json()
    assert now["songs"] == now["takes"] == now["lessons"] == [] and set(now["removed"]) == {song, other, a, b, drill}
    assert api.post("/api/v1/songs/import", files={"file": ("x.f0c", f0c)}).json()["song_id"] == song  # wanted after all
    assert song not in api.get("/api/v1/sync").json()["removed"]


def test_hidden_notes_are_not_expected(client):
    """A transcribed part whose two least sure notes were hidden while it was played."""
    api, tmp = client
    write_midi(tmp / "m.mid", MELODY)
    with (tmp / "m.mid").open("rb") as f:
        song = api.post("/api/v1/songs/import", files={"file": ("m.mid", f)}).json()["song_id"]
    notes = api.get(f"/api/v1/songs/{song}").json()["tracks"][0]["notes"]
    for n, sure in zip(notes, (0.9, 0.2, 0.8, 0.3, 0.2)):
        n |= {"confidence": sure, "source": "basic_pitch"}
    notes[4]["source"] = "human_edit"
    api.patch(f"/api/v1/songs/{song}/tracks/midi_ch1", json={"notes": notes})
    body = {"song_id": song, "reference_track_id": "midi_ch1", "user_take": take([MELODY[i] for i in (0, 2, 4)])}
    all_, some = (api.post("/api/v1/sessions", json=body | x).json()["summary"] for x in ({}, {"min_confidence": 0.5}))
    assert (all_["reference_notes"], all_["missed"], some["reference_notes"], some["missed"]) == (5, 2, 3, 0)


def test_pitch_curves_can_be_left_out_and_are_kept(client):
    api, tmp = client
    write_midi(tmp / "m.mid", MELODY)
    with (tmp / "m.mid").open("rb") as f:
        song = api.post("/api/v1/songs/import", files={"file": ("m.mid", f)}).json()["song_id"]
    url = f"/api/v1/songs/{song}"
    notes = lambda q="": api.get(url + q).json()["tracks"][0]["notes"]  # noqa: E731
    curve = [{"t_offset_sec": 0.0, "freq_hz": 440.0, "cents": 3.0}]
    api.patch(f"{url}/tracks/midi_ch1", json={"notes": [n | {"pitch_contour": curve} for n in notes()]})
    slim = notes("?contours=false")
    assert all("pitch_contour" not in n for n in slim)
    slim[0]["start_sec"] += 0.01
    slim[1] |= {"pitch_midi": 50, "pitch_contour": None}  # another pitch: the measured curve is wrong
    assert api.patch(f"{url}/tracks/midi_ch1", json={"notes": slim}).status_code == 200
    assert [bool(n["pitch_contour"]) for n in notes()] == [True, False, True, True, True]


def test_recording_is_named_if_it_is_there(client):
    api, tmp = client
    (tmp / "x.wav").write_bytes(b"x")
    assert api.post("/api/v1/recording", json={"audio_path": str(tmp / "x.wav")}).json()["audio_path"] == str(tmp / "x.wav")
    assert api.post("/api/v1/recording", json={"audio_path": str(tmp / "no.wav")}).status_code == 404


def test_export_of_a_stretch(client):
    api, tmp = client
    write_midi(tmp / "m.mid", MELODY)
    with (tmp / "m.mid").open("rb") as f:
        url = f"/api/v1/songs/{api.post('/api/v1/songs/import', files={'file': ('m.mid', f)}).json()['song_id']}"
    notes = api.get(url).json()["tracks"][0]["notes"]
    a, b = notes[1]["start_sec"], notes[3]["start_sec"]
    r = api.get(f"{url}/export.mid?from_sec={a}&to_sec={b}")
    (tmp / "part.mid").write_bytes(r.content)
    with (tmp / "part.mid").open("rb") as f:
        again = api.get(f"/api/v1/songs/{api.post('/api/v1/songs/import', files={'file': ('p.mid', f)}).json()['song_id']}").json()["tracks"][0]["notes"]
    assert [(n["pitch_midi"], round(n["start_sec"], 2)) for n in again] == [(n["pitch_midi"], round(n["start_sec"] - a, 2)) for n in notes[1:3]]
    assert api.get(f"{url}/export.mid?from_sec=5&to_sec=2").status_code == 422
