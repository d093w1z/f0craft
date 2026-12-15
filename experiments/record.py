"""Record the takes the P6 and P8 gates need: shows what to play, records the mic, writes the labels.

    python experiments/record.py guitar-chords     # P8: about 3 minutes
    python experiments/record.py piano-chords
    python experiments/record.py guitar            # P6: single notes and a tune, about 2 minutes
    python experiments/record.py voice --low A2    # --low: the lowest note you sing comfortably
    python experiments/record.py keyboard          # a keyboard or piano heard by the mic

    --mic NAME      another input (names: pactl list short sources)
    --no-click      no headphones: follow the beats on screen only
    --slower        60 beats a minute rather than 80

Wear headphones: the click must not reach the mic. Each take is a WAV with a .json of what was
asked for when, counted in recorded samples. Only the level and the background are checked here, not the result: a
take is repeated because you played it wrong, not because the recogniser got it wrong.
"""

from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
import soundfile as sf

ROOT = Path(__file__).resolve().parents[1]
SR, COUNT_IN = 48000, 4
NAMES = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"]
CHORDS = {
    "guitar": ["C", "G", "Am", "Em", "D", "A", "E", "Dm", "G7", "C", "E7", "Am", "A7", "D", "Em", "G"],
    "piano": ["C", "F", "G", "Am", "Dm", "Em", "G7", "Cmaj7", "D", "A", "E", "Cm", "Fm", "Gm", "Am7", "Dm7"],
}
TUNE = [(0, 1), (0, 1), (7, 1), (7, 1), (9, 1), (9, 1), (7, 2), (5, 1), (5, 1), (4, 1), (4, 1), (2, 1), (2, 1), (0, 2)]  # Twinkle


def note_name(m: int) -> str:
    return f"{NAMES[m % 12]}{m // 12 - 1}"


def note_number(name: str) -> int:
    m = re.fullmatch(r"([A-Ga-g]#?)(-?\d)", name)
    if not m or m[1].upper() not in NAMES:
        raise argparse.ArgumentTypeError(f"{name!r} is not a note like A2 or F#3")
    return NAMES.index(m[1].upper()) + 12 * (int(m[2]) + 1)


def plan(which: str, low: int = 48) -> list[dict]:
    """The takes of a set. cues: (chord symbol or MIDI note, beats)."""
    if which.endswith("-chords"):
        inst = which.removesuffix("-chords")
        again = "strum on every beat" if inst == "guitar" else "play the chord on every beat"
        return [{"gate": "chords", "instrument": inst, "style": style, "how": how, "cues": [(c, 4) for c in CHORDS[inst]]}
                for style, how in (("strummed" if inst == "guitar" else "repeated", again),
                                   ("held", "play each chord once and let it ring"))]
    notes, root = {"guitar": ([40, 45, 50, 55, 59, 64, 67, 69, 72, 76], 55),
                   "voice": ([low + s for s in (0, 2, 4, 5, 7, 9, 11, 12)], low),
                   "keyboard": ([48, 52, 55, 60, 64, 67, 72, 76, 79, 84], 60)}[which]
    kind = "melodic" if which == "keyboard" else which  # the profile it is played under
    return [{"gate": "pitch", "instrument": which, "kind": kind, "style": "steady", "how": "one steady note at a time, held for its four beats",
             "cues": [(n, 4) for n in notes]},
            {"gate": "pitch", "instrument": which, "kind": kind, "style": "tune", "how": "Twinkle Twinkle with the click, " + ("each note its own 'ta'" if which == "voice" else "letting go of each note before the next"),
             "cues": [(root + s, b) for s, b in TUNE]}]


def timed(take: dict, bpm: float) -> dict:
    """The take as stored beside its WAV: cues as [label, start, end] in seconds."""
    t, cues = COUNT_IN * 60 / bpm, []
    for label, beats in take["cues"]:
        cues.append([label, round(t, 4), round(t + beats * 60 / bpm, 4)])
        t = cues[-1][2]
    return take | {"bpm": bpm, "cues": cues}


def click(seconds: float, bpm: float) -> np.ndarray:
    x = np.zeros(int(seconds * SR), np.float32)
    t = np.arange(int(0.03 * SR)) / SR
    for i in range(int(seconds * bpm / 60)):
        at = round(i * 60 / bpm * SR)
        tick = 0.3 * np.sin(2 * np.pi * (1600 if i % 4 == 0 else 1100) * t) * np.exp(-t * 150)
        x[at:at + len(tick)] += tick[:len(x) - at]
    return x


def background(x: np.ndarray) -> str | None:
    """What is wrong with the silence of the count-in, if anything. The engine listens above -45 dBFS."""
    x = x[SR // 2:] / 32768  # the mic settles first
    if 10 * np.log10(np.mean(x ** 2) + 1e-12) < -50:
        return None
    power, hz = np.abs(np.fft.rfft(x * np.hanning(len(x)))) ** 2, np.fft.rfftfreq(len(x), 1 / SR)
    for mains in (50, 60):
        if power[(np.abs(hz - mains * np.maximum(1, np.round(hz / mains))) < 2)].sum() > 0.5 * power.sum():
            return f"there is a loud {mains} Hz hum: try batteries, another socket or unplugging USB, or move the mic"
    return "the room is loud even when nobody plays: move closer and turn the input down"


def record(take: dict, out: Path, mic: str | None, with_click: bool) -> str | None:
    """Records one take, prompting by recorded samples. Returns what is wrong with it, if anything."""
    bpm, cues, end = take["bpm"], take["cues"], take["cues"][-1][2] + 1.0
    show = lambda c: c if isinstance(c, str) else note_name(c)  # noqa: E731
    cmd = ["pw-record", "--rate", str(SR), "--channels", "1", "--format", "s16", "--latency", "20ms", "--raw"]
    with tempfile.TemporaryDirectory() as d:
        sf.write(Path(d) / "click.wav", click(cues[-1][2], bpm), SR)
        rec = subprocess.Popen(cmd + (["--target", mic] if mic else []) + ["-"], stdout=subprocess.PIPE)
        ticks = None
        data, last = bytearray(), -1
        try:
            while len(data) < end * SR * 2:
                chunk = rec.stdout.read1(4096)
                if not chunk:
                    return "the microphone stopped; check the --mic name"
                if with_click and ticks is None:  # starts with the first samples
                    ticks = subprocess.Popen(["pw-play", str(Path(d) / "click.wav")])
                data += chunk
                beat = int(len(data) / 2 / SR * bpm / 60)
                if beat == last:
                    continue
                last = beat
                now = (beat + 0.5) * 60 / bpm
                k = next((i for i, (_, a, b) in enumerate(cues) if a <= now < b), None)
                if k is not None:
                    nxt = show(cues[k + 1][0]) if k + 1 < len(cues) else "end"
                    dots = "●" * (beat - round(cues[k][1] * bpm / 60) + 1)
                    line = f"  \033[1;32m{show(cues[k][0]):<6}\033[0m {dots:<4}   next: {nxt}"
                elif beat < COUNT_IN:
                    line = f"  ready… {COUNT_IN - beat}   first: \033[1m{show(cues[0][0])}\033[0m"
                else:
                    line = "  done"
                print(f"\r\033[K{line}", end="", flush=True)
        finally:
            for p in (rec, ticks):
                if p:
                    p.terminate()
                    p.wait()
            print()
    x = np.frombuffer(bytes(data[:len(data) // 2 * 2]), "<i2")
    sf.write(out, x, SR, subtype="PCM_16")
    out.with_suffix(".json").write_text(json.dumps(take, indent=1) + "\n")
    played = np.abs(x[int(cues[0][1] * SR):].astype(int))
    if played.max() >= 32767:
        return "it clipped: move back or turn the input down"
    if np.sqrt(np.mean(played.astype(float) ** 2)) < 32768 * 10 ** (-45 / 20):
        return "it is very quiet: move closer or turn the input up"
    return background(x[:int(cues[0][1] * SR)])


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("set", choices=["guitar-chords", "piano-chords", "guitar", "voice", "keyboard"])
    p.add_argument("--low", type=note_number, default=48, metavar="NOTE")
    p.add_argument("--mic")
    p.add_argument("--no-click", action="store_true")
    p.add_argument("--slower", action="store_true")
    a = p.parse_args()
    takes = plan(a.set, a.low)
    out = ROOT / "test-data" / ("chords" if a.set.endswith("-chords") else "instruments")
    out.mkdir(parents=True, exist_ok=True)
    for i, take in enumerate(takes, 1):
        take = timed(take, 60 if a.slower else 80)
        wav = out / f"{take['instrument']}_{take['style']}.wav"
        seq = " ".join(c if isinstance(c, str) else note_name(c) for c, *_ in take["cues"])
        print(f"\nTake {i} of {len(takes)}: {take['how']}.\n  {seq}")
        if wav.exists() and input(f"  {wav.name} exists. Record it again? [y/N] ").strip().lower() != "y":
            continue
        while True:
            input(f"  {take['cues'][-1][2]:.0f} seconds. Press Enter to start. ")
            problem = record(take, wav, a.mic, not a.no_click)
            print(f"  {'Recorded, but ' + problem if problem else 'Recorded, sound fine'}.")
            if input("  Enter to keep it, r to play it again: ").strip().lower() != "r":
                break
    gate = "08-chords/chord_recordings.py" if a.set.endswith("-chords") else "11-instrument-validation/pitch_recordings.py"
    print(f"\nSaved in {out.relative_to(ROOT)}. Score them with: .venv/bin/python experiments/{gate}")


if __name__ == "__main__":
    try:
        main()
    except (KeyboardInterrupt, EOFError):
        sys.exit("\nstopped")
