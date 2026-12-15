"""Public recordings of real players, for the parts of P6 and P8 nobody here can play.

    python experiments/datasets.py        # about 1.2 GB, into ~/.cache/f0craft-datasets

guitarset    360 takes by six guitarists through a microphone, with the notes of every string and
             the chords. Xi et al., ISMIR 2018. CC BY 4.0. https://zenodo.org/records/3371780
vocadito     40 clips of solo singing, with pitch checked by hand and notes marked by two people.
             Bittner et al., 2021. CC BY 4.0. https://zenodo.org/records/5578807
smd-piano    50 performances on a Disklavier through microphones, with the piano's own key and
             pedal data. Mueller et al., ISMIR 2011. CC BY-NC-SA 3.0: for local testing only.
             https://www.audiolabs-erlangen.de/resources/MIR/SMD/midi

None of it belongs in this repository.
"""

from __future__ import annotations

import hashlib
import re
import subprocess
import zipfile
from pathlib import Path
from urllib.request import urlopen

ROOT = Path.home() / ".cache/f0craft-datasets"
ZENODO = "https://zenodo.org/api/records/{}/files/{}/content"
ZIPS = [  # folder, record, file, md5, unpacked into
    ("guitarset", 3371780, "annotation.zip", "b39b78e63d3446f2e54ddb7a54df9b10", "annotation"),
    ("guitarset", 3371780, "audio_mono-mic.zip", "275966d6610ac34999b58426beb119c3", "audio"),
    ("vocadito", 5578807, "vocadito.zip", "dea40fd18f14d899643c4ba221b33a46", "."),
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
    for name in ("guitarset", "vocadito", "smd-piano"):
        (ROOT / name / ".complete").touch()


if __name__ == "__main__":
    fetch()
