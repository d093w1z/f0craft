"""f0craft.sqlite (spec §5): WAL mode, JSON payloads.

Differences from the spec's DDL, all needed to store real UMDS documents:
- tracks are keyed by (song_id, track_id): UMDS track ids are unique within a song, not
  across songs (every analysed song has a `full_mix_analysis` track). Sessions reference
  tracks by the same pair.
- songs.document_payload keeps the document's metadata and global_analysis, so GET
  /songs/{id} returns the full UMDS document.
- import_jobs tracks the background analysis of an uploaded audio file.
"""

from __future__ import annotations

import json
import sqlite3
from datetime import datetime, timezone
from pathlib import Path

from core.schema.umds import Track, UMDSDocument

SCHEMA = """
CREATE TABLE IF NOT EXISTS songs (
    song_id TEXT PRIMARY KEY,
    title TEXT NOT NULL,
    artist TEXT,
    duration_sec REAL NOT NULL,
    source_type TEXT NOT NULL,
    audio_path TEXT,
    tuning_a4_hz REAL DEFAULT 440.0,
    bpm REAL,
    musical_key TEXT,
    time_signature TEXT,
    document_payload JSON NOT NULL,
    created_at TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS tracks (
    song_id TEXT NOT NULL REFERENCES songs(song_id) ON DELETE CASCADE,
    track_id TEXT NOT NULL,
    role TEXT NOT NULL,
    instrument TEXT NOT NULL,
    provenance TEXT NOT NULL,
    algorithm TEXT,
    umds_payload JSON NOT NULL,
    created_at TEXT NOT NULL,
    PRIMARY KEY (song_id, track_id)
);

CREATE TABLE IF NOT EXISTS practice_sessions (
    session_id TEXT PRIMARY KEY,
    song_id TEXT NOT NULL REFERENCES songs(song_id),
    reference_track_id TEXT NOT NULL,
    user_track_id TEXT NOT NULL,
    mode TEXT NOT NULL,
    playback_rate REAL DEFAULT 1.0,
    composite_score REAL NOT NULL,
    note_accuracy REAL NOT NULL,
    timing_error_ms REAL NOT NULL,
    intonation_error_cents REAL,
    report_payload JSON NOT NULL,
    created_at TEXT NOT NULL,
    FOREIGN KEY (song_id, reference_track_id) REFERENCES tracks(song_id, track_id),
    FOREIGN KEY (song_id, user_track_id) REFERENCES tracks(song_id, track_id)
);

CREATE TABLE IF NOT EXISTS lessons (
    lesson_id TEXT PRIMARY KEY,
    song_id TEXT NOT NULL REFERENCES songs(song_id),
    session_id TEXT REFERENCES practice_sessions(session_id),
    target_instrument TEXT NOT NULL,
    difficulty_level INTEGER NOT NULL,
    lesson_payload JSON NOT NULL,
    created_at TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS hardware_profiles (
    device_uid TEXT PRIMARY KEY,
    device_name TEXT NOT NULL,
    sample_rate INTEGER NOT NULL,
    buffer_size INTEGER NOT NULL,
    input_latency_offset_ms REAL NOT NULL,
    calibrated_at TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS import_jobs (
    job_id TEXT PRIMARY KEY,
    filename TEXT NOT NULL,
    state TEXT NOT NULL,          -- queued | running | done | failed | cancelled
    stage TEXT,                   -- while running: the analysis stage (core.analysis.pipeline.STAGES)
    progress REAL,                -- while running: 0..1 overall
    song_id TEXT,
    error TEXT,
    created_at TEXT NOT NULL,
    finished_at TEXT
);

CREATE TABLE IF NOT EXISTS removed (  -- songs and takes: a phone that still has one doesn't send it again
    id TEXT PRIMARY KEY,
    removed_at TEXT NOT NULL
);
"""


def now() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="seconds")


def connect(path: Path) -> sqlite3.Connection:
    path.parent.mkdir(parents=True, exist_ok=True)
    conn = sqlite3.connect(path, check_same_thread=False, isolation_level=None)  # autocommit; explicit transactions
    conn.row_factory = sqlite3.Row
    conn.execute("PRAGMA journal_mode=WAL")
    conn.execute("PRAGMA foreign_keys=ON")
    conn.execute("PRAGMA busy_timeout=5000")
    conn.executescript(SCHEMA)
    for table, col in (("import_jobs", "stage TEXT"), ("import_jobs", "progress REAL"),  # libraries made before these existed
                       ("practice_sessions", "title TEXT")):  # a take's name, if it was given one
        if col.split()[0] not in {r[1] for r in conn.execute(f"PRAGMA table_info({table})")}:
            conn.execute(f"ALTER TABLE {table} ADD COLUMN {col}")
    return conn


def put_track(conn: sqlite3.Connection, song_id: str, track: Track) -> None:
    conn.execute(
        "INSERT INTO tracks (song_id, track_id, role, instrument, provenance, algorithm, umds_payload, created_at)"
        " VALUES (?,?,?,?,?,?,?,?) ON CONFLICT (song_id, track_id) DO UPDATE SET role=excluded.role,"
        " instrument=excluded.instrument, provenance=excluded.provenance, algorithm=excluded.algorithm,"
        " umds_payload=excluded.umds_payload",
        (song_id, track.track_id, track.role, track.instrument, track.provenance, track.algorithm,
         track.model_dump_json(), now()))


def remove_take(conn: sqlite3.Connection, session_id: str) -> None:
    """The take, what was played, and the exercises written for it, but for those that were practised."""
    s = conn.execute("SELECT song_id, user_track_id FROM practice_sessions WHERE session_id=?", (session_id,)).fetchone()
    lessons = [r[0] for r in conn.execute("SELECT lesson_id FROM lessons WHERE session_id=?", (session_id,))]
    conn.execute("DELETE FROM lessons WHERE session_id=?", (session_id,))
    conn.execute("DELETE FROM practice_sessions WHERE session_id=?", (session_id,))
    conn.execute("DELETE FROM tracks WHERE song_id=? AND track_id=?", (s["song_id"], s["user_track_id"]))
    for lesson in lessons:
        conn.execute("DELETE FROM tracks WHERE song_id=? AND instr(track_id, ?)=1 AND track_id NOT IN"
                     " (SELECT reference_track_id FROM practice_sessions WHERE song_id=?)",
                     (s["song_id"], f"drill_{lesson[:8]}", s["song_id"]))
    conn.execute("INSERT OR REPLACE INTO removed VALUES (?,?)", (session_id, now()))


def remove_song(conn: sqlite3.Connection, song_id: str) -> None:
    """The song with its takes and lessons."""
    conn.execute("INSERT OR REPLACE INTO removed SELECT session_id, ? FROM practice_sessions WHERE song_id=?", (now(), song_id))
    for table in ("lessons", "practice_sessions", "tracks", "songs"):  # in this order: each refers to the next
        conn.execute(f"DELETE FROM {table} WHERE song_id=?", (song_id,))
    conn.execute("INSERT OR REPLACE INTO removed VALUES (?,?)", (song_id, now()))


def put_document(conn: sqlite3.Connection, doc: UMDSDocument, audio_path: str | None) -> str:
    g, m = doc.global_analysis, doc.metadata
    song_id = str(doc.song_id)
    head = doc.model_dump(mode="json", exclude={"tracks"})
    ts = g.time_signature
    conn.execute("BEGIN")
    try:
        conn.execute("DELETE FROM removed WHERE id=?", (song_id,))  # imported again
        conn.execute(
            "INSERT INTO songs (song_id, title, artist, duration_sec, source_type, audio_path, tuning_a4_hz, bpm,"
            " musical_key, time_signature, document_payload, created_at) VALUES (?,?,?,?,?,?,?,?,?,?,?,?)",
            (song_id, m.title, m.artist, m.duration_sec, m.source_type, audio_path, m.tuning_a4_hz,
             g.tempo.bpm if g.tempo else None, f"{g.key.root} {g.key.mode}" if g.key else None,
             f"{ts.numerator}/{ts.denominator}" if ts else None, json.dumps(head), now()))
        for t in doc.tracks:
            put_track(conn, song_id, t)
        conn.execute("COMMIT")
    except BaseException:
        conn.execute("ROLLBACK")
        raise
    return song_id


def get_document(conn: sqlite3.Connection, song_id: str, contours: bool = True) -> UMDSDocument | None:
    row = conn.execute("SELECT document_payload FROM songs WHERE song_id = ?", (song_id,)).fetchone()
    if not row:
        return None
    tracks = [json.loads(r["umds_payload"]) for r in
              conn.execute("SELECT umds_payload FROM tracks WHERE song_id = ? ORDER BY rowid", (song_id,))]
    if not contours:
        for n in (n for t in tracks for n in t["notes"]):
            n["pitch_contour"] = None
    return UMDSDocument.model_validate({**json.loads(row["document_payload"]), "tracks": tracks}, strict=False)
