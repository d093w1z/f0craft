"""Phase 3 test set: chord progressions rendered with a sampled acoustic piano (FluidR3 GM
via fluidsynth), with exact ground truth for tempo, beats, downbeats, key and chords.

    python experiments/03-song-analysis/make_testset.py OUT_DIR   # <name>.wav + <name>.truth.json

Chord symbols follow Harte syntax (C:maj, A:min7, G:7).
"""

from __future__ import annotations

import json
import random
import subprocess
import sys
from pathlib import Path

import mido

SOUNDFONT = Path("/usr/share/soundfonts/FluidR3_GM.sf2")
SR = 44100
LEAD_IN = 0.75  # seconds of silence before the first beat
PPQ = 480

PC = {"C": 0, "C#": 1, "Db": 1, "D": 2, "D#": 3, "Eb": 3, "E": 4, "F": 5, "F#": 6, "Gb": 6,
      "G": 7, "G#": 8, "Ab": 8, "A": 9, "A#": 10, "Bb": 10, "B": 11}
INTERVALS = {"maj": (0, 4, 7), "min": (0, 3, 7), "7": (0, 4, 7, 10), "maj7": (0, 4, 7, 11), "min7": (0, 3, 7, 10)}

# (name, bpm, beats per bar, key, style, drums, bass, progression: one chord per bar, or "X|Y" = two per bar)
SONGS = [
    ("pop_120", 120, 4, "C:maj", "block", True, True, "C:maj G:maj A:min F:maj"),
    ("ballad_72", 72, 4, "C:maj", "arpeggio", False, False, "C:maj A:min D:min G:7"),
    ("jazz_100", 100, 4, "C:maj", "block", False, True, "D:min7|G:7 C:maj7 A:7 D:min7|G:7 C:maj7"),
    ("minor_90", 90, 4, "A:min", "arpeggio", False, True, "A:min F:maj C:maj G:maj"),
    ("waltz_150", 150, 3, "G:maj", "waltz", False, True, "G:maj D:maj E:min C:maj"),
    ("rock_140", 140, 4, "E:maj", "block", True, True, "E:maj A:maj B:maj A:maj"),
    ("slow_60", 60, 4, "F:maj", "ballad", False, True, "F:maj Bb:maj C:7 F:maj"),
    ("fast_160", 160, 4, "D:maj", "block", True, True, "D:maj G:maj B:min A:maj"),
]
REPEATS = 4  # times through the progression


def chord_pcs(symbol: str) -> tuple[int, list[int]]:
    root, quality = symbol.split(":")
    return PC[root], [(PC[root] + i) % 12 for i in INTERVALS[quality]]


def voicing(symbol: str, around: int = 64) -> list[int]:
    """Close voicing of the chord tones nearest `around` (smooth voice leading)."""
    _, pcs = chord_pcs(symbol)
    return sorted(min((pc + 12 * o for o in range(3, 7)), key=lambda m: abs(m - around)) for pc in pcs)


def render_song(spec, out_dir: Path, seed: int) -> Path:
    name, bpm, meter, key, style, drums, bass, prog = spec
    rng = random.Random(seed)
    beat = 60.0 / bpm
    bars = [bar.split("|") for bar in prog.split()] * REPEATS
    events = []  # (time_sec, channel, note, velocity, duration_sec)
    chords, beats = [], []
    t = LEAD_IN
    for bar in bars:
        per = meter / len(bar)  # beats per chord
        for sym in bar:
            notes = voicing(sym)
            root = chord_pcs(sym)[0]
            chords.append({"start": t, "end": t + per * beat, "symbol": sym})
            for b in range(int(per)):
                bt = t + b * beat
                vel = lambda base: max(1, min(127, base + rng.randint(-8, 8)))
                jit = lambda: rng.uniform(-0.004, 0.004)  # human timing, ±4 ms
                if style == "block" or (style == "waltz" and b > 0):
                    for n in notes:
                        events.append((bt + jit(), 0, n, vel(70 if b else 82), beat * 0.9))
                elif style == "arpeggio":
                    seq = notes + [notes[0] + 12]  # chord tones then the root an octave up
                    for half in (0, 1):
                        n = seq[(2 * b + half) % len(seq)]
                        events.append((bt + half * beat / 2 + jit(), 0, n, vel(66), beat * 0.9))
                elif style == "ballad" and b == 0:
                    for n in notes:
                        events.append((bt + jit(), 0, n, vel(64), per * beat * 0.95))
                if style == "waltz" and b == 0:
                    events.append((bt + jit(), 0, 36 + root, vel(84), beat * 0.9))
                if bass and (b == 0 or (b == 2 and meter == 4)):
                    events.append((bt + jit(), 1, 28 + (root - 4) % 12, vel(90), beat * 1.8))  # root in E1..D#2
                if drums:
                    beat_in_bar = (len(beats)) % meter
                    events.append((bt, 9, 36 if beat_in_bar % 2 == 0 else 38, vel(96), 0.1))  # kick / snare
                    events += [(bt + h * beat / 2, 9, 42, vel(60), 0.05) for h in (0, 1)]       # closed hats
                beats.append({"time": bt, "beat_number": len(beats) % meter + 1})
            t += per * beat
    duration = t + 2.0

    # MIDI at the true tempo so ticks map exactly to seconds.
    mid = mido.MidiFile(ticks_per_beat=PPQ)
    track = mido.MidiTrack()
    mid.tracks.append(track)
    track.append(mido.MetaMessage("set_tempo", tempo=mido.bpm2tempo(bpm)))
    track.append(mido.Message("program_change", channel=0, program=0))   # acoustic grand
    track.append(mido.Message("program_change", channel=1, program=32))  # acoustic bass
    ticks = lambda s: int(round(s / beat * PPQ))
    msgs = []
    for when, ch, note, v, dur in events:
        msgs.append((ticks(when), 1, mido.Message("note_on", channel=ch, note=note, velocity=v)))
        msgs.append((ticks(when + dur), 0, mido.Message("note_off", channel=ch, note=note, velocity=0)))
    last = 0
    for tick, _, msg in sorted(msgs, key=lambda m: (m[0], m[1])):
        track.append(msg.copy(time=tick - last))
        last = tick
    track.append(mido.MetaMessage("end_of_track", time=ticks(duration) - last))
    midi_path = out_dir / f"{name}.mid"
    mid.save(midi_path)

    wav = out_dir / f"{name}.wav"
    subprocess.run(["fluidsynth", "-ni", "-q", "-g", "0.7", "-r", str(SR), "-F", str(wav), str(SOUNDFONT), str(midi_path)],
                   check=True, capture_output=True)
    truth = {"name": name, "bpm": bpm, "meter": meter, "key": key, "lead_in_sec": LEAD_IN,
             "beats": beats, "chords": chords, "duration_sec": duration}
    (out_dir / f"{name}.truth.json").write_text(json.dumps(truth, indent=1))
    return wav


def build(out_dir: Path) -> list[Path]:
    if not SOUNDFONT.exists():
        raise FileNotFoundError(f"{SOUNDFONT} (Arch: pacman -S soundfont-fluid fluidsynth)")
    out_dir.mkdir(parents=True, exist_ok=True)
    return [render_song(s, out_dir, seed=i) for i, s in enumerate(SONGS)]


if __name__ == "__main__":
    for p in build(Path(sys.argv[1] if len(sys.argv) > 1 else "out")):
        print(p)
