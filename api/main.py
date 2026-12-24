"""f0craft-api (spec §4.2): library, sessions, scoring, tutor, calibration over f0craft.sqlite.

    python -m api.main            # http://127.0.0.1:8000, data in $F0CRAFT_DATA (~/.local/share/f0craft)
    python -m api.main --serve    # for other computers: https on every address, with a login (api/login.py)

On a computer connected to such a server, the first form runs api/relay.py instead.

Additions to the spec's endpoint table, needed by the practice loop:
GET /api/v1/songs (library), GET /api/v1/jobs (imports being analysed),
GET /api/v1/jobs/{id} (audio analysis progress), POST /api/v1/jobs/{id}/cancel, GET /api/v1/songs/{id}/export.mid,
PATCH and DELETE /api/v1/songs/{id} and /api/v1/sessions/{id} (rename, remove), GET /api/v1/songs/{id}/audio (the recording), GET /api/v1/sync (what a phone compares itself with), GET /api/v1/lessons/{id}, GET /api/v1/hardware/calibration?device_uid=..., and import with
a song_id form field to attach a MIDI file's tracks to an existing song (e.g. a melody
reference for an analysed recording). The built interface (ui/dist) is served at /.
"""

from __future__ import annotations

import hashlib
import io
import json
import os
import re
import secrets
import shutil
import sqlite3
import subprocess
import sys
import uuid
from contextlib import closing, contextmanager
from datetime import datetime, timezone
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from typing import Literal

import numpy as np
from fastapi import Depends, FastAPI, File, Form, HTTPException, Request, Response, UploadFile
from fastapi.middleware.cors import CORSMiddleware
from fastapi.responses import FileResponse, JSONResponse
from fastapi.staticfiles import StaticFiles
from pydantic import BaseModel, Field, ValidationError

from api import db
from api.login import connection, data_dir as default_data_dir, server_login
from core import instruments, progress
from core.midi_file import cut, document_from_midi, midi_from_document, tracks_from_midi
from core.musicxml_file import document_from_musicxml
from core.schema.umds import Track, UMDSDocument
from core.scoring.chord_scorer import score_chords
from core.scoring.scorer import score
from core.tutor.llm import Unavailable

AUDIO = {".wav", ".flac", ".mp3", ".ogg", ".m4a", ".aac", ".opus"}
MIDI = {".mid", ".midi"}
UMDS = {".f0c", ".json"}
SCORE = {".musicxml", ".mxl", ".xml"}
UI = Path(__file__).resolve().parents[1] / "ui/dist"  # the built interface


class SessionIn(BaseModel):
    song_id: str
    reference_track_id: str
    mode: Literal["jam_sync", "dtw_practice"] = "jam_sync"
    # How the take was heard; harmonica = audio. "chords" is judged against the song's chord lane.
    instrument: Literal["midi", "audio", "harmonica", "chords"] = "midi"
    user_take: dict  # UMDS Track, as f0craft-rt's session_take sends it
    take_id: uuid.UUID | None = None  # the engine's: becomes the session's id, so a take sent twice is stored once
    loop_start_sec: float | None = None
    loop_end_sec: float | None = None
    start_sec: float = 0  # where it began, if inside the region: after a change of speed
    end_sec: float | None = None  # continuous song time when the jam stopped
    playback_rate: float = 1.0
    transpose: int = Field(0, ge=-72, le=72)  # half steps the part was moved by, when it was played in another key or octave
    min_confidence: float = Field(0, ge=0, le=1)  # notes of the part less sure than this were hidden, so not played
    played_at: datetime | None = None  # a take made without the server arrives later; None: now
    telemetry: dict | None = None  # engine-side context (latency compensation etc.), kept with the report


class LessonIn(BaseModel):
    session_id: str
    instrument: Literal["keyboard", "piano", "guitar", "harmonica", "voice", "melodic"] = "harmonica"
    key: str = "C"  # harmonica key
    layout: Literal["richter", "overblow", "chromatic"] = "richter"  # harmonica: plain, with overblows, 12-hole chromatic
    difficulty_level: int | None = Field(None, ge=1, le=5)  # None: the song's level from its progress


class TitleIn(BaseModel):
    title: str = Field(max_length=200)


class RecordingIn(BaseModel):
    audio_path: str


class CalibrationIn(BaseModel):
    device_uid: str
    device_name: str
    sample_rate: int = Field(gt=0)
    buffer_size: int = Field(gt=0)
    input_latency_offset_ms: float = Field(gt=0)  # the calibrated round trip


def only_this_computer(app: FastAPI) -> None:
    """Without a login, only pages served from this computer may use the API: not a site that is open in
    the browser and posts to localhost, nor one whose name has been pointed at 127.0.0.1."""
    here = re.compile(r"(https?://)?(localhost|127\.0\.0\.1)(:\d+)?")

    @app.middleware("http")
    async def check(request: Request, call_next):
        for name in ("host", "origin"):
            if (v := request.headers.get(name)) and not here.fullmatch(v):
                return JSONResponse({"detail": f"{name} {v} is not this computer"}, 403)
        return await call_next(request)

    app.add_middleware(CORSMiddleware, allow_origin_regex=here.pattern, allow_methods=["*"], allow_headers=["*"],
                       expose_headers=["X-F0Craft-Away"])


def serve_page(app: FastAPI) -> None:
    if UI.is_dir():  # call it last: every route before it goes first
        app.mount("/", StaticFiles(directory=UI, html=True))


def file_tag(src: Path) -> str:
    """Names what was made from a file, as long as the file is the same."""
    st = src.stat()
    return hashlib.sha256(f"{src.resolve()}|{st.st_size}|{st.st_mtime_ns}".encode()).hexdigest()[:16]


def surer(t: Track, least: float) -> Track:
    """The part without the notes the analysis was less sure of; corrected ones stay."""
    return t.model_copy(update={"notes": [n for n in t.notes if n.source == "human_edit" or n.confidence >= least]}) if least else t


def transposed(t: Track, by: int) -> Track:
    """The part as it was played, for scoring. Raises ValueError if a note leaves the MIDI range."""
    if not by:
        return t
    d = t.model_dump()
    for n in d["notes"]:
        n["pitch_midi"] += by
    for ch in d["chords"]:
        ch["root"], ch["bass"] = moved(ch["root"], by), ch["bass"] and moved(ch["bass"], by)
        ch["symbol"] = re.sub(r"(^|/)([A-G][#b]?)", lambda m: m[1] + moved(m[2], by), ch["symbol"])
    return Track.model_validate(d)


def moved(pitch_class: str, by: int) -> str:
    return PITCHES[(PITCHES_AT[pitch_class[0]] + {"#": 1, "b": -1}.get(pitch_class[1:], 0) + by) % 12]


PITCHES = ["C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"]
PITCHES_AT = {"C": 0, "D": 2, "E": 4, "F": 5, "G": 7, "A": 9, "B": 11}


@contextmanager
def whole(c: sqlite3.Connection):
    """All of it, or nothing."""
    c.execute("BEGIN")
    try:
        yield
        c.execute("COMMIT")
    except BaseException:
        c.execute("ROLLBACK")
        raise


def database(db_path: Path):
    """The dependency that gives an endpoint its connection."""
    def conn():
        c = db.connect(db_path)
        try:
            yield c
        finally:
            c.close()
    return conn


def calibration_routes(app: FastAPI, db_path: Path) -> None:
    conn = database(db_path)

    @app.put("/api/v1/hardware/calibration")
    def put_calibration(cal: CalibrationIn, c=Depends(conn)):
        c.execute("INSERT INTO hardware_profiles VALUES (?,?,?,?,?,?) ON CONFLICT (device_uid) DO UPDATE SET"
                  " device_name=excluded.device_name, sample_rate=excluded.sample_rate, buffer_size=excluded.buffer_size,"
                  " input_latency_offset_ms=excluded.input_latency_offset_ms, calibrated_at=excluded.calibrated_at",
                  (cal.device_uid, cal.device_name, cal.sample_rate, cal.buffer_size, cal.input_latency_offset_ms, db.now()))
        return cal.model_dump() | {"calibrated_at": db.now()}

    @app.get("/api/v1/hardware/calibration")
    def get_calibration(device_uid: str, c=Depends(conn)):
        row = c.execute("SELECT * FROM hardware_profiles WHERE device_uid=?", (device_uid,)).fetchone()
        if not row:
            raise HTTPException(404, "no calibration stored for this device")
        return dict(row)


def create_app(data_dir: Path | None = None, tutor=None, password: str | None = None) -> FastAPI:
    """With a password, every request must carry it and the page isn't served: that runs beside the engine."""
    data = Path(data_dir or default_data_dir())
    files = data / "files"
    files.mkdir(parents=True, exist_ok=True)
    for old in (*files.glob("stretch_*.wav"), *files.glob("guide_*.wav")):  # made for Play until the engine did it itself
        old.unlink(missing_ok=True)
    db_path = data / "f0craft.sqlite"
    with closing(db.connect(db_path)) as c:  # an analysis cut off by a restart won't finish
        c.execute("UPDATE import_jobs SET state='failed', error='Interrupted: f0craft-api was restarted. Import the file again.',"
                  " finished_at=? WHERE state IN ('queued', 'running')", (db.now(),))
    jobs = ThreadPoolExecutor(max_workers=1)  # analysis is GPU/CPU heavy: one at a time
    if tutor is None:
        from core.tutor.lesson import make_lesson as tutor

    if password:
        app = FastAPI(title="f0craft-api", docs_url=None, redoc_url=None, openapi_url=None)

        @app.middleware("http")
        async def login(request: Request, call_next):
            if not secrets.compare_digest(request.headers.get("authorization", "").encode(), f"Bearer {password}".encode()):
                return JSONResponse({"detail": "this server needs a login"}, 401, {"WWW-Authenticate": "Bearer"})
            return await call_next(request)
    else:
        app = FastAPI(title="f0craft-api")
        only_this_computer(app)
    conn = database(db_path)
    calibration_routes(app, db_path)

    cancelled: set[str] = set()  # jobs asked to stop: the next progress report raises Cancelled

    class Cancelled(Exception):
        pass

    def run_import(job_id: str, path: Path, title: str | None) -> None:
        from core.analysis.pipeline import analyze

        def report(stage: str, f: float) -> None:
            if job_id in cancelled:
                raise Cancelled
            c.execute("UPDATE import_jobs SET stage=?, progress=? WHERE job_id=?", (stage, f, job_id))

        c = db.connect(db_path)
        try:
            if job_id in cancelled:
                raise Cancelled
            c.execute("UPDATE import_jobs SET state='running' WHERE job_id=?", (job_id,))
            doc = analyze(path, report)
            if title:
                doc = doc.model_copy(update={"metadata": doc.metadata.model_copy(update={"title": title})})
            song_id = db.put_document(c, doc, str(path))
            c.execute("UPDATE import_jobs SET state='done', song_id=?, finished_at=? WHERE job_id=?",
                      (song_id, db.now(), job_id))
        except Cancelled:  # the worker subprocess was killed on the way out (pipeline.stem_note_tracks)
            c.execute("UPDATE import_jobs SET state='cancelled', finished_at=? WHERE job_id=?", (db.now(), job_id))
            path.unlink(missing_ok=True)  # no song refers to it
        except Exception as e:  # reported through GET /jobs/{id}
            error = ("ffmpeg could not read this file as audio." if isinstance(e, subprocess.CalledProcessError)
                     and Path(str(e.cmd[0])).name in ("ffmpeg", "ffprobe") else f"{type(e).__name__}: {e}")
            c.execute("UPDATE import_jobs SET state='failed', error=?, finished_at=? WHERE job_id=?",
                      (error[:2000], db.now(), job_id))
        finally:
            cancelled.discard(job_id)
            c.close()

    @app.post("/api/v1/songs/import", status_code=201)
    def import_song(response: Response, file: UploadFile = File(...), title: str | None = Form(None),
                    song_id: str | None = Form(None), c=Depends(conn)):
        ext = Path(file.filename or "").suffix.lower()
        if ext not in AUDIO | MIDI | UMDS | SCORE:
            raise HTTPException(415, f"unsupported file type {ext or '(none)'}: use audio, MIDI, MusicXML or .f0c")
        stored = files / f"{uuid.uuid4().hex}{ext}"  # never the client's name: no path tricks
        given, stem = title, Path(file.filename or "").stem or None  # the client's name is only ever a title
        title = title or stem
        with stored.open("wb") as out:
            shutil.copyfileobj(file.file, out)

        if song_id:
            if ext not in MIDI:
                raise HTTPException(400, "only a MIDI file can be attached to an existing song")
            if not c.execute("SELECT 1 FROM songs WHERE song_id=?", (song_id,)).fetchone():
                raise HTTPException(404, "song not found")
            tracks, _ = tracks_from_midi(stored, prefix=f"midi_{stored.stem[:6]}")
            for t in tracks:
                db.put_track(c, song_id, t)
            return {"song_id": song_id, "track_ids": [t.track_id for t in tracks]}
        try:
            if ext in UMDS:
                doc = UMDSDocument.model_validate_json(stored.read_bytes())
                if c.execute("SELECT 1 FROM songs WHERE song_id=?", (str(doc.song_id),)).fetchone():
                    return {"song_id": str(doc.song_id)}  # sent again, as a phone does that missed the answer: what is here stays
                return {"song_id": db.put_document(c, doc, None)}
            if ext in MIDI:
                return {"song_id": db.put_document(c, document_from_midi(stored, title), None)}
            if ext in SCORE:  # the score's own title goes before the file's name
                return {"song_id": db.put_document(c, document_from_musicxml(stored, given, stem), None)}
        except ValidationError as e:
            raise HTTPException(422, f"not a valid UMDS document: {e.errors()[:3]}")
        except ValueError as e:
            raise HTTPException(422, str(e))
        job_id = str(uuid.uuid4())
        c.execute("INSERT INTO import_jobs (job_id, filename, state, created_at) VALUES (?,?,?,?)",
                  (job_id, file.filename or stored.name, "queued", db.now()))
        jobs.submit(run_import, job_id, stored, title)
        response.status_code = 202
        return {"job_id": job_id, "state": "queued"}

    # A stretch of sound taken apart, for a project: its stems and their notes, not a song. Kept here, not with
    # the imports; the stems stay until the server starts again.
    stem_jobs: dict[str, dict] = {}
    stems_dir = files / "stems"
    shutil.rmtree(stems_dir, ignore_errors=True)

    def run_stems(job_id: str, path: Path) -> None:
        from core.analysis import pipeline

        job, out = stem_jobs[job_id], stems_dir / job_id
        names = list(pipeline.STAGES)
        a, b = pipeline.STAGES["separating"], pipeline.STAGES["chords"]

        def report(stage: str, f: float) -> None:
            if job_id in cancelled:
                raise Cancelled
            if stage in pipeline.STAGES and stage not in ("done", "chords"):
                s, e = pipeline.STAGES[stage], pipeline.STAGES[names[names.index(stage) + 1]]
                job.update(stage=stage, progress=round((s + (e - s) * f - a) / (b - a), 3))

        try:
            if job_id in cancelled:
                raise Cancelled
            if not pipeline.ML_PYTHON.exists():
                raise RuntimeError("Separating needs the model environment, which isn't installed.")
            job["state"] = "running"
            out.mkdir(parents=True, exist_ok=True)
            tracks = pipeline.stem_note_tracks(path, out, report)
            job.update(state="done", progress=1.0, tracks=tracks, stems=sorted(p.stem for p in out.glob("*.wav")))
        except Cancelled:
            job["state"] = "cancelled"
            shutil.rmtree(out, ignore_errors=True)
        except Exception as e:
            job.update(state="failed", error=str(e)[:2000] if isinstance(e, RuntimeError) else f"{type(e).__name__}: {e}"[:2000])
            shutil.rmtree(out, ignore_errors=True)
        finally:
            cancelled.discard(job_id)
            path.unlink(missing_ok=True)

    @app.post("/api/v1/stems", status_code=202)
    def separate(file: UploadFile = File(...)):
        """A stretch of sound to take apart: a job; GET /jobs/{id}/tracks and /jobs/{id}/stems/{name} once done."""
        ext = Path(file.filename or "").suffix.lower()
        if ext not in AUDIO:
            raise HTTPException(415, f"unsupported file type {ext or '(none)'}: use audio")
        stored = files / f"{uuid.uuid4().hex}{ext}"
        with stored.open("wb") as out:
            shutil.copyfileobj(file.file, out)
        job_id = str(uuid.uuid4())
        stem_jobs[job_id] = {"job_id": job_id, "filename": file.filename or stored.name, "state": "queued", "stage": None, "progress": 0.0}
        jobs.submit(run_stems, job_id, stored)
        return {"job_id": job_id, "state": "queued"}

    def stem_job(job_id: str) -> dict:
        job = stem_jobs.get(job_id)
        if not job or job["state"] != "done":
            raise HTTPException(404 if not job else 409, "job not found" if not job else f"the job is {job['state']}")
        return job

    @app.get("/api/v1/jobs/{job_id}/tracks")
    def stem_tracks(job_id: str):
        job = stem_job(job_id)
        return {"tracks": job["tracks"], "stems": job["stems"]}

    @app.get("/api/v1/jobs/{job_id}/stems/{name}")
    def stem_audio(job_id: str, name: str):
        if name not in stem_job(job_id)["stems"]:  # only names it made: no path tricks
            raise HTTPException(404, "no such stem")
        return FileResponse(stems_dir / job_id / f"{name}.wav", media_type="audio/wav")

    @app.get("/api/v1/jobs")
    def active_jobs(c=Depends(conn)):
        """Imports still being analysed, oldest first: the UI shows them after a reload."""
        return [dict(r) for r in c.execute(
            "SELECT * FROM import_jobs WHERE state IN ('queued', 'running') ORDER BY created_at")]

    @app.post("/api/v1/jobs/{job_id}/cancel", status_code=202)
    def cancel_job(job_id: str, c=Depends(conn)):
        if job := stem_jobs.get(job_id):
            if job["state"] not in ("queued", "running"):
                raise HTTPException(409, f"the job is {job['state']}")
            cancelled.add(job_id)
            return {"job_id": job_id, "state": "cancelling"}
        row = c.execute("SELECT state FROM import_jobs WHERE job_id=?", (job_id,)).fetchone()
        if not row:
            raise HTTPException(404, "job not found")
        if row["state"] not in ("queued", "running"):
            raise HTTPException(409, f"the import is {row['state']}")
        cancelled.add(job_id)
        return {"job_id": job_id, "state": "cancelling"}

    @app.get("/api/v1/jobs/{job_id}")
    def get_job(job_id: str, c=Depends(conn)):
        if job := stem_jobs.get(job_id):
            return {k: v for k, v in job.items() if k not in ("tracks", "stems")}
        row = c.execute("SELECT * FROM import_jobs WHERE job_id=?", (job_id,)).fetchone()
        if not row:
            raise HTTPException(404, "job not found")
        return dict(row)

    @app.get("/api/v1/songs")
    def list_songs(c=Depends(conn)):
        rows = c.execute("SELECT song_id, title, artist, duration_sec, source_type, audio_path, bpm, musical_key,"
                         " time_signature, created_at FROM songs ORDER BY created_at DESC").fetchall()
        out = []
        for r in rows:
            tracks = c.execute("SELECT track_id, role, instrument, provenance, algorithm,"
                               " json_array_length(umds_payload, '$.notes') AS notes FROM tracks WHERE song_id=?"
                               " ORDER BY rowid", (r["song_id"],)).fetchall()
            out.append(dict(r) | {"tracks": [dict(t) for t in tracks]})
        return out

    @app.get("/api/v1/songs/{song_id}")
    def get_song(song_id: str, takes: bool = True, contours: bool = True, c=Depends(conn)):
        """contours: with the pitch curve of every note. They are most of a song's size; left out, the
        notes have no pitch_contour at all, and patch_track keeps the stored ones."""
        doc = db.get_document(c, song_id, contours)
        if not doc:
            raise HTTPException(404, "song not found")
        if not takes:
            doc = doc.model_copy(update={"tracks": [t for t in doc.tracks if t.role != "user_take"]})
        # As text at once: FastAPI would take the thousands of notes apart again.
        left_out = None if contours else {"tracks": {"__all__": {"notes": {"__all__": {"pitch_contour"}}}}}
        return Response(doc.model_dump_json(exclude=left_out), media_type="application/json")

    @app.patch("/api/v1/songs/{song_id}")
    def rename_song(song_id: str, body: TitleIn, c=Depends(conn)):
        if not (title := body.title.strip()):
            raise HTTPException(422, "a song needs a name")
        if not c.execute("UPDATE songs SET title=?, document_payload=json_set(document_payload, '$.metadata.title', ?) WHERE song_id=?",
                         (title, title, song_id)).rowcount:
            raise HTTPException(404, "song not found")
        return {"song_id": song_id, "title": title}

    @app.delete("/api/v1/songs/{song_id}")
    def remove_song(song_id: str, c=Depends(conn)):
        """The song, its takes and lessons, and the recording that was imported for it."""
        row = c.execute("SELECT audio_path FROM songs WHERE song_id=?", (song_id,)).fetchone()
        if not row:
            raise HTTPException(404, "song not found")
        with whole(c):
            db.remove_song(c, song_id)
        src = Path(row["audio_path"] or "")
        if row["audio_path"] and src.parent == files and src.is_file() \
                and not c.execute("SELECT 1 FROM songs WHERE audio_path=?", (row["audio_path"],)).fetchone():
            tag = file_tag(src)
            for p in [src, files / f"peaks_{tag}.json", files / f"wav_{uuid.UUID(song_id).hex}.wav"]:
                p.unlink(missing_ok=True)
        return {"song_id": song_id}

    @app.get("/api/v1/sync")
    def sync(c=Depends(conn)):
        """What is here, for a phone to fetch and send what is missing. `revision` changes when the song's parts do."""
        songs = []
        for r in c.execute("SELECT song_id, title, audio_path, document_payload FROM songs ORDER BY created_at"):
            h = hashlib.sha256(r["document_payload"].encode())
            for t in c.execute("SELECT umds_payload FROM tracks WHERE song_id=? AND role != 'user_take' AND instr(track_id, 'drill_') != 1 ORDER BY rowid", (r["song_id"],)):
                h.update(t["umds_payload"].encode())
            songs.append({"song_id": r["song_id"], "title": r["title"], "revision": h.hexdigest()[:16],
                          "recording": bool(r["audio_path"]) and Path(r["audio_path"]).is_file()})
        return {"songs": songs, "takes": [r[0] for r in c.execute("SELECT session_id FROM practice_sessions ORDER BY created_at")],
                "lessons": [dict(r) for r in c.execute("SELECT lesson_id, song_id FROM lessons ORDER BY created_at")],
                "removed": [r[0] for r in c.execute("SELECT id FROM removed")],
                "jobs": active_jobs(c)}

    @app.get("/api/v1/songs/{song_id}/export.mid")
    def export_midi(song_id: str, tracks: str | None = None, from_sec: float = 0, to_sec: float = 0, c=Depends(conn)):
        """The song as a Standard MIDI file, for a DAW or notation program: its parts (or the
        comma-separated track ids asked for), tempo, meter, sections and chord symbols. With to_sec,
        only what lies between the two, beginning at the first beat of the file."""
        doc = db.get_document(c, song_id)
        if not doc:
            raise HTTPException(404, "song not found")
        if to_sec:
            if not 0 <= from_sec < to_sec:
                raise HTTPException(422, "from_sec must be before to_sec")
            doc = cut(doc, from_sec, to_sec)
        mid = midi_from_document(doc, tracks.split(",") if tracks else None)
        if len(mid.tracks) < 2:
            raise HTTPException(422, "no part with notes to export")
        out = io.BytesIO()
        mid.save(file=out)
        name = re.sub(r"[^\w\- ]+", "", doc.metadata.title or "").strip() or "song"
        return Response(out.getvalue(), media_type="audio/midi",
                        headers={"Content-Disposition": f'attachment; filename="{name}.mid"'})

    @app.get("/api/v1/songs/{song_id}/audio")
    def song_audio(song_id: str, wav: bool = False, c=Depends(conn)):
        """The song's recording as a file, for a computer or phone that plays it. wav: 48 kHz stereo, decoded
        as for the analysis, so that its times fit: decoders differ in how much silence they leave at the start."""
        row = c.execute("SELECT audio_path FROM songs WHERE song_id=?", (song_id,)).fetchone()
        if not row or not row["audio_path"] or not Path(row["audio_path"]).is_file():
            raise HTTPException(404, "this song has no recording" if row else "song not found")
        if not wav:
            return FileResponse(row["audio_path"])
        path = files / f"wav_{uuid.UUID(song_id).hex}.wav"  # a song's recording never changes
        if not path.exists():
            tmp = path.with_suffix(f".{uuid.uuid4().hex}.part")
            try:
                subprocess.run(["ffmpeg", "-v", "error", "-i", row["audio_path"], "-ar", "48000", "-ac", "2", "-f", "wav", str(tmp)],
                               check=True, capture_output=True)
                tmp.rename(path)
            except subprocess.CalledProcessError as e:
                raise HTTPException(422, f"ffmpeg could not read the recording: {e.stderr.decode(errors='replace')[-200:]}")
            finally:
                tmp.unlink(missing_ok=True)
        return FileResponse(path)

    @app.get("/api/v1/songs/{song_id}/peaks")
    def song_peaks(song_id: str, c=Depends(conn)):
        """The recording's loudest sample per 1/50 s, for the study view's waveform; cached per file."""
        row = c.execute("SELECT audio_path FROM songs WHERE song_id=?", (song_id,)).fetchone()
        if not row:
            raise HTTPException(404, "song not found")
        src = Path(row["audio_path"] or "")
        if not row["audio_path"] or not src.is_file():
            raise HTTPException(404, "this song has no recording")
        path = files / f"peaks_{file_tag(src)}.json"
        if not path.exists():
            raw = subprocess.run(["ffmpeg", "-v", "error", "-i", str(src), "-ac", "1", "-ar", "8000", "-f", "f32le", "-"],
                                 check=True, capture_output=True).stdout
            x = np.abs(np.frombuffer(raw, np.float32))
            x = x[: len(x) // 160 * 160].reshape(-1, 160).max(axis=1)
            tmp = path.with_suffix(".part")
            tmp.write_text(json.dumps({"per_sec": 50, "peaks": np.round(x / (x.max() + 1e-9), 3).tolist()}))
            tmp.rename(path)
        return json.loads(path.read_text())

    @app.post("/api/v1/recording")
    def recording(body: RecordingIn):
        """The recording as a file on this computer, for f0craft-rt. With a server elsewhere, the relay fetches it."""
        path = files / Path(body.audio_path).name if password else Path(body.audio_path)  # no other file of the server's
        if not path.is_file():
            raise HTTPException(404, f"no audio file at {body.audio_path}")
        return {"audio_path": str(path)}

    @app.patch("/api/v1/songs/{song_id}/tracks/{track_id}")
    def patch_track(song_id: str, track_id: str, body: dict, c=Depends(conn)):
        row = c.execute("SELECT umds_payload FROM tracks WHERE song_id=? AND track_id=?", (song_id, track_id)).fetchone()
        if not row:
            raise HTTPException(404, "track not found")
        editable = {"notes", "chords", "sections", "beats"}
        if extra := set(body) - editable:
            raise HTTPException(422, f"only {sorted(editable)} can be corrected, not {sorted(extra)}")
        stored = json.loads(row["umds_payload"])
        curves = {n["note_id"]: n.get("pitch_contour") for n in stored["notes"]}
        if isinstance(body.get("notes"), list):  # a page that wasn't sent them can't send them back
            body = body | {"notes": [{"pitch_contour": curves.get(n.get("note_id"))} | n if isinstance(n, dict) else n for n in body["notes"]]}
        try:
            track = Track.model_validate(stored | body | {"provenance": "human_verified"},
                                         strict=False)
        except ValidationError as e:
            raise HTTPException(422, json.loads(e.json())[:5])
        db.put_track(c, song_id, track)
        return json.loads(track.model_dump_json())

    @app.post("/api/v1/sessions", status_code=201)
    def create_session(s: SessionIn, c=Depends(conn)):
        ref_row = c.execute("SELECT umds_payload FROM tracks WHERE song_id=? AND track_id=?",
                            (s.song_id, s.reference_track_id)).fetchone()
        if not ref_row:
            raise HTTPException(404, "reference track not found")
        session_id = str(s.take_id or uuid.uuid4())

        def stored() -> dict | None:
            row = c.execute("SELECT user_track_id, report_payload FROM practice_sessions WHERE session_id=?", (session_id,)).fetchone()
            report = json.loads(row["report_payload"]) if row else None
            return report and {"session_id": session_id, "user_track_id": row["user_track_id"], "summary": report["summary"], "report": report}

        if s.take_id and (was := stored()):
            return was
        try:
            take = Track.model_validate(s.user_take | {"track_id": f"take_{session_id[:8]}", "role": "user_take"},
                                        strict=False)
        except ValidationError as e:
            raise HTTPException(422, json.loads(e.json())[:5])
        loop = (s.loop_start_sec, s.loop_end_sec) if s.loop_start_sec is not None and s.loop_end_sec else None
        ref = Track.model_validate_json(ref_row["umds_payload"])
        at = min(s.played_at.astimezone(timezone.utc).isoformat(timespec="seconds"), db.now()) if s.played_at else db.now()
        if s.instrument == "chords":
            if s.mode != "jam_sync":
                raise HTTPException(422, "chords are scored with the track, not self-paced")
            if not ref.chords:  # a part without its own chords is played over the song's
                ref = next((t for t in db.get_document(c, s.song_id).tracks if t.chords and t.role != "user_take"), ref)
            try:
                report = score_chords(transposed(ref, s.transpose), take, loop, s.end_sec, start_sec=s.start_sec)
            except ValueError as e:
                raise HTTPException(422, str(e))
        else:
            try:
                ref = surer(transposed(ref, s.transpose), s.min_confidence)
            except ValueError:
                raise HTTPException(422, "moved that far, the part has notes that don't exist")
            report = score(ref, take, s.mode, s.instrument, loop, end_sec=s.end_sec, start_sec=s.start_sec)
        report["telemetry"] = s.telemetry
        report["transpose"] = s.transpose
        report["min_confidence"] = s.min_confidence
        summ = report["summary"]
        into = summ["intonation"]
        cents = None
        if into:
            vals = [v for v in (into["steady_rms_cents"], into["bent_rms_cents"]) if v is not None]
            cents = max(vals) if vals else None
        c.execute("BEGIN")
        try:
            db.put_track(c, s.song_id, take)
            c.execute("INSERT INTO practice_sessions (session_id, song_id, reference_track_id, user_track_id, mode,"
                      " playback_rate, composite_score, note_accuracy, timing_error_ms, intonation_error_cents,"
                      " report_payload, created_at) VALUES (?,?,?,?,?,?,?,?,?,?,?,?)",
                      (session_id, s.song_id, s.reference_track_id, take.track_id, s.mode, s.playback_rate,
                       summ["composite_score"], summ["note_accuracy"], summ["timing_ms"]["mean_abs"] or 0.0, cents,
                       json.dumps(report), at))
            c.execute("COMMIT")
        except BaseException as e:
            c.execute("ROLLBACK")
            if isinstance(e, sqlite3.IntegrityError) and (was := stored()):  # another tab was first
                return was
            raise
        return {"session_id": session_id, "user_track_id": take.track_id, "summary": summ, "report": report}

    @app.patch("/api/v1/sessions/{session_id}")
    def rename_take(session_id: str, body: TitleIn, c=Depends(conn)):
        """A name for the take; an empty one goes back to its number."""
        title = body.title.strip() or None
        if not c.execute("UPDATE practice_sessions SET title=? WHERE session_id=?", (title, session_id)).rowcount:
            raise HTTPException(404, "session not found")
        return {"session_id": session_id, "title": title}

    @app.delete("/api/v1/sessions/{session_id}")
    def remove_take(session_id: str, c=Depends(conn)):
        if not c.execute("SELECT 1 FROM practice_sessions WHERE session_id=?", (session_id,)).fetchone():
            raise HTTPException(404, "session not found")
        with whole(c):
            db.remove_take(c, session_id)
        return {"session_id": session_id}

    @app.get("/api/v1/sessions")
    def list_sessions(song_id: str, c=Depends(conn)):
        rows = c.execute("SELECT s.session_id, s.reference_track_id, s.mode, s.composite_score, s.note_accuracy,"
                         " s.timing_error_ms, s.intonation_error_cents, s.created_at, s.title, s.playback_rate,"
                         " json_extract(s.report_payload, '$.telemetry.instrument.kind') AS instrument,"
                         " (SELECT lesson_id FROM lessons l WHERE l.session_id = s.session_id"
                         "  ORDER BY l.created_at DESC LIMIT 1) AS lesson_id"
                         " FROM practice_sessions s WHERE s.song_id=? ORDER BY s.created_at DESC, s.rowid DESC LIMIT 100",
                         (song_id,)).fetchall()
        return [dict(r) for r in rows]

    def history(c, song_id: str) -> list[dict]:
        """Every session of a song, oldest first; drills are marked (they don't move the level)."""
        rows = c.execute("SELECT session_id, reference_track_id, created_at, composite_score, note_accuracy,"
                         " timing_error_ms, intonation_error_cents, playback_rate FROM practice_sessions"
                         " WHERE song_id=? ORDER BY created_at, rowid", (song_id,)).fetchall()
        return [dict(r) | {"drill": r["reference_track_id"].startswith("drill_")} for r in rows]

    @app.get("/api/v1/progress")
    def get_progress(song_id: str, c=Depends(conn)):
        """Score history and lesson difficulty for one song (spec §6.1.4 milestones)."""
        rows = history(c, song_id)
        takes = [r["composite_score"] for r in rows if not r["drill"]]
        return {"sessions": rows, "difficulty": progress.difficulty(takes),
                "best": max(takes, default=None), "recent_mean": sum(takes[-5:]) / len(takes[-5:]) if takes else None}

    @app.get("/api/v1/sessions/{session_id}/report")
    def get_report(session_id: str, c=Depends(conn)):
        row = c.execute("SELECT * FROM practice_sessions WHERE session_id=?", (session_id,)).fetchone()
        if not row:
            raise HTTPException(404, "session not found")
        return {k: row[k] for k in row.keys() if k != "report_payload"} | {"report": json.loads(row["report_payload"])}

    @app.post("/api/v1/tutor/lesson", status_code=201)
    def create_lesson(body: LessonIn, c=Depends(conn)):
        row = c.execute("SELECT * FROM practice_sessions WHERE session_id=?", (body.session_id,)).fetchone()
        if not row:
            raise HTTPException(404, "session not found")
        try:
            inst = instruments.get(body.instrument, body.key, body.layout)
        except ValueError as e:
            raise HTTPException(422, str(e))
        if json.loads(row["report_payload"]).get("instrument") == "chords":
            raise HTTPException(422, "the coach writes note drills: ask about a take of single notes")
        doc = db.get_document(c, row["song_id"])
        level = body.difficulty_level or progress.difficulty(
            [r["composite_score"] for r in history(c, row["song_id"]) if not r["drill"]])["level"]
        lesson_id = str(uuid.uuid4())
        try:
            report = json.loads(row["report_payload"])
            ref = surer(doc.track(row["reference_track_id"]), report.get("min_confidence", 0))
            if by := report.get("transpose", 0):  # exercises are for the part as it was played, over the chords in that key
                ref = transposed(ref, by)
                g = doc.global_analysis
                doc = doc.model_copy(update={
                    "tracks": [transposed(t.model_copy(update={"notes": []}), by) for t in doc.tracks if t.role != "user_take"],
                    "global_analysis": g.model_copy(update={"key": g.key and g.key.model_copy(update={"root": moved(g.key.root, by)})})})
            lesson = tutor(doc, ref, report, inst, difficulty=level, track_prefix=f"drill_{lesson_id[:8]}")
        except Unavailable as e:
            raise HTTPException(503, str(e))
        except ValueError as e:
            raise HTTPException(422, str(e))
        c.execute("BEGIN")
        try:
            for d in lesson["drills"]:  # stored as tracks, so a drill can be the reference of a session
                db.put_track(c, row["song_id"], Track.model_validate(d["track"], strict=False))
            c.execute("INSERT INTO lessons (lesson_id, song_id, session_id, target_instrument, difficulty_level,"
                      " lesson_payload, created_at) VALUES (?,?,?,?,?,?,?)",
                      (lesson_id, row["song_id"], body.session_id, inst.name, level,
                       json.dumps(lesson), db.now()))
            c.execute("COMMIT")
        except BaseException:
            c.execute("ROLLBACK")
            raise
        return {"lesson_id": lesson_id, "difficulty_level": level} | lesson

    @app.get("/api/v1/lessons/{lesson_id}")
    def get_lesson(lesson_id: str, c=Depends(conn)):
        row = c.execute("SELECT * FROM lessons WHERE lesson_id=?", (lesson_id,)).fetchone()
        if not row:
            raise HTTPException(404, "lesson not found")
        return {"lesson_id": lesson_id, "session_id": row["session_id"], "song_id": row["song_id"], "created_at": row["created_at"]} | json.loads(row["lesson_payload"])

    if not password:
        serve_page(app)
    return app


if __name__ == "__main__":
    import uvicorn

    port = int(os.environ.get("F0CRAFT_API_PORT", "8000"))
    if sys.argv[1:] == ["--serve"]:
        login = server_login()
        uvicorn.run(create_app(password=login.password), host="0.0.0.0", port=port, ssl_certfile=login.cert)
    elif server := connection():
        from api.relay import create_relay

        uvicorn.run(create_relay(default_data_dir(), server), host="127.0.0.1", port=port)
    else:
        uvicorn.run(create_app(), host="127.0.0.1", port=port)
