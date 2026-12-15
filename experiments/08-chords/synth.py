"""Chord recordings to develop against: sampled guitars and pianos (FluidSynth), played in the
shapes players use, with the timing spread of a strum, a detuned instrument and room noise.
They stand in for real playing only as far as the samples do; the P8 gate is on real recordings
(score_recordings.py)."""

from __future__ import annotations

import subprocess
from pathlib import Path

import mido
import numpy as np
import soundfile as sf

FONTS = {"tune": Path("/usr/share/soundfonts/FluidR3_GM.sf2"),
         "held_out": next(iter(Path(__file__).resolve().parents[2].glob(".venv-ml/lib/*/site-packages/pretty_midi/*.sf2")), None)}
SR = 48000
NAMES = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"]
TONES = {"": (0, 4, 7), "m": (0, 3, 7), "7": (0, 4, 7, 10), "maj7": (0, 4, 7, 11), "m7": (0, 3, 7, 10),
         "sus4": (0, 5, 7), "sus2": (0, 2, 7), "dim": (0, 3, 6), "aug": (0, 4, 8)}
OPEN = (40, 45, 50, 55, 59, 64)  # low E first
SHAPES = {  # frets from the low E string, x = not played
    "C": "x32010", "D": "xx0232", "E": "022100", "F": "133211", "G": "320003", "A": "x02220", "B": "x24442",
    "Cm": "x35543", "Dm": "xx0231", "Em": "022000", "Fm": "133111", "Gm": "355333", "Am": "x02210", "Bm": "x24432",
    "C7": "x32310", "D7": "xx0212", "E7": "020100", "G7": "320001", "A7": "x02020", "B7": "x21202",
    "Cmaj7": "x32000", "Dmaj7": "xx0222", "Emaj7": "021100", "Fmaj7": "xx3210", "Gmaj7": "320002", "Amaj7": "x02120",
    "Dm7": "xx0211", "Em7": "020000", "Am7": "x02010", "Bm7": "x20202", "F#m7": "242222",
    "Dsus4": "xx0233", "Esus4": "022200", "Asus4": "x02230", "Dsus2": "xx0230", "Asus2": "x02200",
    "C#m": "x46654", "F#m": "244222", "G#m": "466444", "A#": "x13331", "D#": "x68886", "G#": "466544", "C#": "x46664"}


def split(symbol: str) -> tuple[int, str]:
    root = symbol[:2] if symbol[1:2] == "#" else symbol[:1]
    return NAMES.index(root), symbol[len(root):]


def guitar_notes(symbol: str) -> list[int]:
    return [o + int(f) for o, f in zip(OPEN, SHAPES[symbol]) if f != "x"]


def piano_notes(symbol: str, rng: np.random.Generator) -> list[int]:
    """Right hand: the chord from a random inversion near middle C; usually the root below."""
    root, q = split(symbol)
    tones = [root + t for t in TONES[q]]
    k = int(rng.integers(len(tones)))
    rh = sorted(60 + (t % 12) for t in tones)
    rh = sorted(rh[k:] + [n + 12 for n in rh[:k]]) if rng.random() < 0.5 else rh
    lh = [36 + root + (12 if rng.random() < 0.5 else 0)] if rng.random() < 0.75 else []
    return lh + rh


def render(events: list[tuple[float, float, int, int]], program: int, font: Path, out: Path, cents: float = 0.0,
           noise_db: float = -60.0, seed: int = 0) -> None:
    """events: (start, duration, note, velocity)."""
    mid = mido.MidiFile(ticks_per_beat=960)
    tr = mido.MidiTrack([mido.MetaMessage("set_tempo", tempo=1_000_000), mido.Message("program_change", program=program)])
    mid.tracks.append(tr)
    if cents:
        tr.append(mido.Message("pitchwheel", pitch=round(cents / 200 * 8192)))
    ev = [(round(s * 960), 1, n, v) for s, _, n, v in events] + [(round((s + d) * 960), 0, n, 0) for s, d, n, _ in events]
    last = 0
    for t, on, n, v in sorted(ev):
        tr.append(mido.Message("note_on" if on else "note_off", note=n, velocity=v, time=t - last))
        last = t
    mid.save(out.with_suffix(".mid"))
    subprocess.run(["fluidsynth", "-ni", "-g", "0.6", "-r", str(SR), "-F", str(out), str(font), str(out.with_suffix(".mid"))],
                   check=True, capture_output=True)
    x, _ = sf.read(out, always_2d=True)
    x = x.mean(axis=1)
    x = 0.3 * x / (np.abs(x).max() + 1e-9)
    x += np.random.default_rng(seed).normal(0, 10 ** (noise_db / 20), len(x))
    sf.write(out, x, SR)


def take(instrument: str, symbols: list[str], font: Path, out: Path, *, program: int, beat: float = 0.6, beats: int = 4,
         seed: int = 0, cents: float = 0.0, noise_db: float = -60.0) -> list[tuple[str, float, float]]:
    """A performance of the chords; returns (symbol, start, end) as played."""
    rng = np.random.default_rng(seed)
    ev, truth, t = [], [], 0.5
    for s in symbols:
        length = beat * beats
        if instrument == "guitar":
            notes = guitar_notes(s)
            # Down strums on the beat, lighter up strums between some of them.
            strums = [(b * beat, True) for b in range(beats)] + [((b + 0.5) * beat, False) for b in range(beats) if rng.random() < 0.5]
            strums.sort()
            for (at, down), nxt in zip(strums, [a for a, _ in strums[1:]] + [length]):
                order = notes if down else notes[::-1][:4]
                for i, n in enumerate(order):
                    on = t + at + i * rng.uniform(0.006, 0.018)
                    ev.append((on, max(0.05, t + nxt - on - 0.01), n, int(rng.integers(60, 100) if down else rng.integers(40, 75))))
        else:
            notes = piano_notes(s, rng)
            step = beats if rng.random() < 0.5 else beats // 2  # held, or struck twice
            for b in range(0, beats, step):
                for n in notes:
                    ev.append((t + b * beat + rng.uniform(0, 0.012), step * beat - 0.03, n,
                               int(rng.integers(50, 95))))
        truth.append((s, t, t + length))
        t += length
    render(ev, program, font, out, cents, noise_db, seed)
    return truth


SETS = {"guitar": list(SHAPES), "piano": [r + q for q in TONES for r in NAMES]}


def dataset(font: str, out: Path, seed: int = 1):
    """(name, wav, truth) for each instrument and a few conditions, every chord shape covered."""
    rng = np.random.default_rng(seed)
    programs = {"guitar": [(24, "nylon"), (25, "steel"), (27, "clean electric")], "piano": [(0, "grand"), (1, "bright"), (4, "electric")]}
    for inst, plist in programs.items():
        for k, (prog, label) in enumerate(plist):
            symbols = [str(s) for s in rng.permutation(SETS[inst])]
            wav = out / f"{font}_{inst}_{prog}.wav"
            yield (f"{inst}, {label}", wav,
                   take(inst, symbols, FONTS[font], wav, program=prog, beat=(0.6, 0.5, 0.75)[k], seed=seed * 10 + k,
                        cents=(0.0, 12.0, -15.0)[k] if inst == "guitar" else 0.0, noise_db=(-60, -50, -45)[k]))


def not_chords(font: str, out: Path, seed: int = 5):
    """(name, wav) of things that must not be called chords: melodies one note at a time, and noise."""
    rng = np.random.default_rng(seed)
    for inst, prog, lo, hi in (("guitar", 25, 45, 74), ("piano", 0, 50, 84)):
        t, ev, n = 0.5, [], (lo + hi) // 2
        for _ in range(50):
            n = int(np.clip(n + rng.choice([-5, -4, -3, -2, -1, 1, 2, 3, 4, 5]), lo, hi))
            d = float(rng.choice([0.3, 0.6, 1.0]))
            ev.append((t, d * 0.95, n, int(rng.integers(55, 100))))
            t += d
        wav = out / f"{font}_{inst}_melody.wav"
        render(ev, prog, FONTS[font], wav, noise_db=-55)
        yield f"{inst} melody", wav
    wav = out / "noise.wav"
    sf.write(wav, rng.normal(0, 0.01, SR * 10), SR)
    yield "noise", wav
