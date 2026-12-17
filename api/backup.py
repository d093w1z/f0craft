"""Save everything F0Craft stores to one zip, and bring it back (./f0craft backup, ./f0craft restore).

The zip holds a consistent copy of f0craft.sqlite, taken while the API may be running, and the
imported files. Audio made from those (stretched, guides, waveforms) is left out: the API makes
it again. Stored paths are absolute, so restore points them at the folder restored to.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import socket
import sqlite3
import sys
import tempfile
import zipfile
from contextlib import closing
from datetime import datetime
from pathlib import Path

from api import db
from api.login import connection, data_dir

MADE_AGAIN = ("stretch_", "guide_", "peaks_", "wav_")
KEPT = {"songs": "songs", "practice_sessions": "takes", "lessons": "lessons", "hardware_profiles": "calibrations"}


def stamp() -> str:
    return datetime.now().strftime("%Y-%m-%d-%H%M%S")


def counts(path: Path) -> dict[str, int]:
    with closing(sqlite3.connect(path)) as c:
        return {t: c.execute(f"SELECT count(*) FROM {t}").fetchone()[0] for t in KEPT}


def backup(data: Path, out: Path) -> dict[str, int]:
    if not (data / "f0craft.sqlite").is_file():
        raise ValueError(f"nothing to back up: no f0craft.sqlite in {data}")
    if out.exists():
        raise ValueError(f"{out} already exists")
    part = out.with_name(out.name + ".part")
    try:
        with tempfile.TemporaryDirectory() as tmp:
            copy = Path(tmp) / "f0craft.sqlite"
            with closing(sqlite3.connect(data / "f0craft.sqlite")) as src, closing(sqlite3.connect(copy)) as dst:
                src.backup(dst)
            with zipfile.ZipFile(part, "w", zipfile.ZIP_DEFLATED, compresslevel=1) as z:
                z.writestr("backup.json", json.dumps({"format": 1, "data_dir": str(data)}))
                z.write(copy, "f0craft.sqlite")
                for f in sorted((data / "files").glob("*")):
                    if f.is_file() and f.suffix != ".part" and not f.name.startswith(MADE_AGAIN):
                        z.write(f, f"files/{f.name}")
                for f in sorted((data / "takes-waiting").glob("*.json")):  # played, not stored yet
                    z.write(f, f"takes-waiting/{f.name}")
            part.rename(out)
            return counts(copy)
    finally:
        part.unlink(missing_ok=True)


def restore(src: Path, data: Path) -> tuple[dict[str, int], Path | None]:
    """What came back, and where the data that was there before is now."""
    data.parent.mkdir(parents=True, exist_ok=True)
    new = Path(tempfile.mkdtemp(prefix=f"{data.name}.restoring-", dir=data.parent))  # beside it: the swap is a rename
    try:
        with zipfile.ZipFile(src) as z:
            if not {"backup.json", "f0craft.sqlite"} <= set(z.namelist()):
                raise ValueError(f"{src} is not an F0Craft backup")
            info = json.loads(z.read("backup.json"))
            if info["format"] != 1:
                raise ValueError(f"{src} was made by a newer F0Craft")
            z.extractall(new)  # checks every file's CRC
        (new / "backup.json").unlink()
        (new / "files").mkdir(exist_ok=True)
        with closing(db.connect(new / "f0craft.sqlite")) as c:
            if (ok := c.execute("PRAGMA integrity_check").fetchone()[0]) != "ok":
                raise ValueError(f"the database in {src} is damaged: {ok}")
            old_files, new_files = f"{info['data_dir']}/files/", f"{data}/files/"
            c.execute("UPDATE songs SET audio_path = replace(audio_path, ?, ?)", (old_files, new_files))
            for e in (True, False):  # a path in JSON, with letters like é escaped or not
                c.execute("UPDATE songs SET document_payload = replace(document_payload, ?, ?)",
                          tuple(json.dumps(p, ensure_ascii=e)[1:-1] for p in (old_files, new_files)))
        new.chmod(0o755)  # mkdtemp's is 0700
        got = counts(new / "f0craft.sqlite")
        before = None
        if data.exists():
            before = data.with_name(f"{data.name}.before-restore-{stamp()}")
            data.rename(before)
        new.rename(data)
        return got, before
    finally:
        shutil.rmtree(new, ignore_errors=True)  # gone already if it worked


def api_running() -> bool:
    with socket.socket() as s:
        return s.connect_ex(("127.0.0.1", int(os.environ.get("F0CRAFT_API_PORT", "8000")))) == 0


def main() -> None:
    p = argparse.ArgumentParser(prog="f0craft", description="Back up or restore F0Craft's data.")
    sub = p.add_subparsers(dest="cmd", required=True)
    sub.add_parser("backup").add_argument("file", type=Path, nargs="?", default=Path.home() / f"f0craft-backup-{stamp()}.zip")
    sub.add_parser("restore").add_argument("file", type=Path)
    a = p.parse_args()
    try:
        if server := connection():  # else this would save the old library, and seem to have saved the one in use
            raise ValueError(f"this computer's library is on {server.host}: run it there, or ./f0craft disconnect first.")
        if a.cmd == "backup":
            got, before = backup(data_dir(), a.file), None
            print(f"Saved to {a.file} ({a.file.stat().st_size / 1e6:.0f} MB)")
        else:
            if api_running():
                raise ValueError("F0Craft is running. Stop it, then restore.")
            got, before = restore(a.file, data_dir())
            print(f"Restored to {data_dir()}")
    except (ValueError, OSError, KeyError, sqlite3.Error, zipfile.BadZipFile) as e:
        sys.exit(f"f0craft: {e}")
    print("  " + ", ".join(f"{got[t]} {name}" for t, name in KEPT.items()))
    if before:
        print(f"  What was there before is in {before}")


if __name__ == "__main__":
    main()
