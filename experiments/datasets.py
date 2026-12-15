"""Public recordings of real players, for the parts of P6 and P8 nobody here can play.

    python experiments/datasets.py        # about 1.7 GB, into ~/.cache/f0craft-datasets

guitarset    360 takes by six guitarists through a microphone, with the notes of every string and
             the chords. Xi et al., ISMIR 2018. CC BY 4.0. https://zenodo.org/records/3371780
vocadito     40 clips of solo singing, with pitch checked by hand and notes marked by two people.
             Bittner et al., 2021. CC BY 4.0. https://zenodo.org/records/5578807
vocalset     "Row, Row, Row Your Boat" by 19 trained singers, with the note written and the note sung
             marked for every syllable. Wilkins et al., ISMIR 2018; notes: Faghih & Timoney, 2022.
             CC BY 4.0. https://zenodo.org/records/10200775
csd          Children's Song Dataset: 50 English songs by one professional singer, with their notes.
             Choi et al., 2020. CC BY-NC-SA 4.0: for local testing only.
             https://zenodo.org/records/4916302
smd-piano    50 performances on a Disklavier through microphones, with the piano's own key and
             pedal data. Mueller et al., ISMIR 2011. CC BY-NC-SA 3.0: for local testing only.
             https://www.audiolabs-erlangen.de/resources/MIR/SMD/midi

None of it belongs in this repository.
"""

from __future__ import annotations

import hashlib
import io
import re
import subprocess
import time
import zipfile
from pathlib import Path
from urllib.request import Request, urlopen

ROOT = Path.home() / ".cache/f0craft-datasets"
ZENODO = "https://zenodo.org/api/records/{}/files/{}/content"
ZIPS = [  # folder, record, file, md5, unpacked into
    ("guitarset", 3371780, "annotation.zip", "b39b78e63d3446f2e54ddb7a54df9b10", "annotation"),
    ("guitarset", 3371780, "audio_mono-mic.zip", "275966d6610ac34999b58426beb119c3", "audio"),
    ("vocadito", 5578807, "vocadito.zip", "dea40fd18f14d899643c4ba221b33a46", "."),
]
PARTS = [  # folder, record, file, the members wanted: these archives are mostly other things
    ("vocalset", 10200775, "VocalSet.zip", r"VocalSet/(FULL/.*|annotations/extended 1/without file header/straight/)\w+_row_straight\.(wav|csv)"),
    ("csd", 4916302, "CSD.zip", r"CSD/english/(wav|csv)/en\d+a\.(wav|csv)"),
]
SMD = "https://www.audiolabs-erlangen.de"
SMD_FILES = {"mid": SMD + "/content/resources/MIR/SMD/02_midi/data/midi/{}.mid",
             "mp3": SMD + "/resources/MIR/SMD/midi/data/mp3_44100_stereo/{}.mp3"}


def have(name: str) -> bool:
    return (ROOT / name / ".complete").exists()


def get(url: str, to: Path) -> None:
    if to.exists():
        return
    part = to.with_name(to.name + ".part")
    with urlopen(url, timeout=120) as r, part.open("wb") as f:
        while block := r.read(1 << 20):
            f.write(block)
    part.rename(to)


class Remote(io.RawIOBase):
    """A file on a server, read in ranges, so that zipfile can take single members out of it."""

    def __init__(self, url: str):
        self.url, self.at = url, 0
        with urlopen(Request(url, headers={"Range": "bytes=0-0"}), timeout=60) as r:
            if r.status != 206:
                raise OSError(f"{url} cannot be read in parts")
            self.size = int(r.headers["Content-Range"].split("/")[1])

    def readable(self) -> bool:
        return True

    def seekable(self) -> bool:
        return True

    def tell(self) -> int:
        return self.at

    def seek(self, offset: int, whence: int = 0) -> int:
        self.at = (0, self.at, self.size)[whence] + offset
        return self.at

    def readinto(self, b) -> int:
        end = min(self.size, self.at + len(b)) - 1
        if end < self.at:
            return 0
        for wait in (5, 20, 60, None):  # Zenodo times out now and then
            try:
                with urlopen(Request(self.url, headers={"Range": f"bytes={self.at}-{end}"}), timeout=120) as r:
                    data = r.read()
                break
            except OSError:
                if wait is None:
                    raise
                time.sleep(wait)
        b[:len(data)] = data
        self.at += len(data)
        return len(data)


def fetch() -> None:
    for name, record, file, md5, into in ZIPS:
        (ROOT / name).mkdir(parents=True, exist_ok=True)
        z = ROOT / name / file
        print(f"{name}: {file}", flush=True)
        get(ZENODO.format(record, file), z)
        with z.open("rb") as f:
            if hashlib.file_digest(f, "md5").hexdigest() != md5:
                raise SystemExit(f"{z} is damaged: delete it and run this again")
        with zipfile.ZipFile(z) as a:
            a.extractall(ROOT / name / into, [m for m in a.namelist() if not m.startswith("__MACOSX")])
    for name, record, file, wanted in PARTS:
        with zipfile.ZipFile(io.BufferedReader(Remote(ZENODO.format(record, file)), 1 << 23)) as a:
            members = [m for m in a.infolist() if re.fullmatch(wanted, m.filename)]
            print(f"{name}: {len(members)} files", flush=True)
            for m in members:
                to = ROOT / name / m.filename
                if not to.exists() or to.stat().st_size != m.file_size:
                    a.extract(m, ROOT / name)  # checks the member's CRC
    d = ROOT / "smd-piano"
    d.mkdir(exist_ok=True)
    names = sorted(set(re.findall(r"data/midi/([\w.-]+)\.mid\"", urlopen(SMD + "/resources/MIR/SMD/midi", timeout=60).read().decode())))
    print(f"smd-piano: {len(names)} performances", flush=True)
    if len(names) != 50:
        raise SystemExit("the Saarland Music Data page has changed: expected 50 performances")
    for n in names:
        for ext, url in SMD_FILES.items():
            get(url.format(n), d / f"{n}.{ext}")
        if not (d / f"{n}.wav").exists():
            subprocess.run(["ffmpeg", "-nostdin", "-y", "-loglevel", "error", "-i", f"{n}.mp3", "-ac", "1", "-ar", "48000", f"{n}.wav"],
                           cwd=d, check=True)
    for name in ("guitarset", "vocadito", "vocalset", "csd", "smd-piano"):
        (ROOT / name / ".complete").touch()


if __name__ == "__main__":
    fetch()
