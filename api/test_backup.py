"""A backup restored to another folder has everything, its songs' recordings included."""

import sqlite3
from contextlib import closing
from pathlib import Path

import pytest

from api import db
from api.backup import KEPT, backup, restore
from core.schema.umds import Track, UMDSDocument


SONG = "6f2b8a52-5a53-4f0e-9d4c-0f5f0f7c1a11"


def fill(data: Path) -> None:
    (data / "files").mkdir(parents=True)
    audio = data / "files/ab12.wav"
    audio.write_bytes(b"sound")
    (data / "takes-waiting").mkdir()
    (data / "takes-waiting/t1.json").write_text("{}")
    (data / "files/stretch_ab_0.50.wav").write_bytes(b"made again")
    track = {"track_id": "t", "role": "melody", "instrument": "x", "provenance": "human_verified", "notes": []}
    doc = UMDSDocument.model_validate({
        "schema_version": "1.0.0", "generator": "test", "song_id": SONG, "global_analysis": {}, "tracks": [track, track | {"track_id": "take"}],
        "metadata": {"title": "One", "duration_sec": 1.0, "source_type": "audio_file", "sample_rate": 48000, "source_uri": str(audio)}}, strict=False)
    with closing(db.connect(data / "f0craft.sqlite")) as c:
        db.put_document(c, doc, str(audio))
        c.execute("INSERT INTO practice_sessions VALUES ('p1',?,'t','take','jam_sync',1,90,1,0,0,'{}','now',NULL)", (SONG,))
        c.execute("INSERT INTO lessons VALUES ('l1',?,'p1','voice',1,'{}','now')", (SONG,))
        c.execute("INSERT INTO hardware_profiles VALUES ('mic','Mic',48000,256,12.5,'now')")


def rows(data: Path) -> dict:
    with closing(sqlite3.connect(data / "f0craft.sqlite")) as c:
        return {t: c.execute(f"SELECT * FROM {t}").fetchall() for t in (*KEPT, "tracks")}


def test_backup_and_restore(tmp_path):
    old, new, z = tmp_path / "old é", tmp_path / "new", tmp_path / "b.zip"
    fill(old)
    assert backup(old, z) == dict.fromkeys(KEPT, 1)
    with pytest.raises(ValueError, match="already exists"):
        backup(old, z)

    fill(new)  # what is there already is moved aside, not lost
    got, before = restore(z, new)
    assert got == dict.fromkeys(KEPT, 1) and (before / "files/ab12.wav").exists()
    assert sorted(f.name for f in (new / "files").iterdir()) == ["ab12.wav"]
    assert (new / "takes-waiting/t1.json").read_text() == "{}"
    a, b = rows(old), rows(new)
    assert {t: a[t] for t in a if t != "songs"} == {t: b[t] for t in b if t != "songs"}
    with closing(db.connect(new / "f0craft.sqlite")) as c:
        song = c.execute("SELECT audio_path FROM songs").fetchone()
        assert Path(song["audio_path"]).read_bytes() == b"sound" and Path(song["audio_path"]).is_relative_to(new)
        assert db.get_document(c, SONG).metadata.source_uri == str(new / "files/ab12.wav")


def test_a_bad_backup_changes_nothing(tmp_path):
    data, z = tmp_path / "data", tmp_path / "b.zip"
    fill(data)
    z.write_bytes(b"not a zip")
    before = rows(data)
    with pytest.raises(Exception):
        restore(z, data)
    assert rows(data) == before and sorted(p.name for p in tmp_path.iterdir()) == ["b.zip", "data"]
