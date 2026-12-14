"""Synthetic diatonic-harmonica test signals with frame-level ground truth.

Not a physical reed model: harmonic stacks whose f0 follows a known trajectory,
plus the failure modes the spec calls out — breath rumble below 150 Hz,
broadband hiss, and low draw notes whose 2nd harmonic is louder than the
fundamental (octave-jump bait).

    python experiments/02-harmonica-pitch/synth.py OUT_DIR    # writes harp_c.wav + harp_c.truth.json

Also hosts the Richter layout and harmonica tab parsing shared with score_recordings.py.
"""

from __future__ import annotations

import json
import re
import sys
import wave
from pathlib import Path

import numpy as np

SR = 48000
HOP = 256
A4 = 440.0

# C harp (C4 = 60); other keys transpose (G..B below C, Db..F# above), as RichterHarmonica.
BLOW = [60, 64, 67, 72, 76, 79, 84, 88, 91, 96]
DRAW = [62, 67, 71, 74, 77, 81, 83, 86, 89, 93]
KEY_OFFSET = {"G": -5, "Ab": -4, "G#": -4, "A": -3, "Bb": -2, "A#": -2, "B": -1, "C": 0, "Db": 1, "C#": 1,
              "D": 2, "Eb": 3, "D#": 3, "E": 4, "F": 5, "F#": 6, "Gb": 6}


def reed_midi(hole: int, breath: str, bend: int = 0, key: str = "C") -> int:
    return (BLOW if breath == "blow" else DRAW)[hole - 1] + bend + KEY_OFFSET[key]


def max_bend(hole: int, breath: str) -> int:
    """Depth the reed can bend down (0 if it is the lower reed of its hole)."""
    blow, draw = BLOW[hole - 1], DRAW[hole - 1]
    higher = "draw" if draw > blow else "blow"
    return abs(draw - blow) - 1 if breath == higher else 0


_TAB = re.compile(r"^(-?)(10|[1-9])('*)(~?)$")


def parse_tab(token: str) -> dict:
    """Standard harmonica tab: 4 = 4 blow, -4 = 4 draw, -3'' = 3 draw whole-step bend,
    8' = 8 blow half-step bend, ~ suffix = vibrato."""
    m = _TAB.match(token)
    if not m:
        raise ValueError(f"bad tab token {token!r} (examples: 4  -4  -3''  8'  -4~)")
    breath, hole, bend = ("draw" if m[1] else "blow"), int(m[2]), -len(m[3])
    if -bend > max_bend(hole, breath):
        raise ValueError(f"{token!r}: hole {hole} {breath} cannot bend {-bend} semitone(s)")
    if bend and m[4]:
        raise ValueError(f"{token!r}: vibrato on a held bend is not supported")
    return {"token": token, "hole": hole, "breath": breath, "bend": bend, "vibrato": bool(m[4])}


def events_from_tab(tab: str) -> list[dict]:
    events = []
    for tok in tab.split():
        n = parse_tab(tok)
        if n["bend"]:
            events.append({"kind": "bend", "hole": n["hole"], "breath": n["breath"], "bend": n["bend"]})
        elif n["vibrato"]:
            events.append({"kind": "vibrato", "hole": n["hole"], "breath": n["breath"], "rate": 5.5, "depth": 30, "dur": 1.2})
        else:
            events.append({"kind": "steady", "hole": n["hole"], "breath": n["breath"], "dur": 0.8})
    return events


def score() -> list[dict]:
    """The test phrase: every natural reed, vibrato, and each draw bend 1/2/3/4/6."""
    events = []
    for h in range(1, 11):
        for b in ("blow", "draw"):
            events.append({"kind": "steady", "hole": h, "breath": b, "dur": 0.45})
    events += [
        {"kind": "vibrato", "hole": 4, "breath": "draw", "rate": 5.5, "depth": 35, "dur": 1.2},
        {"kind": "vibrato", "hole": 5, "breath": "blow", "rate": 6.5, "depth": 20, "dur": 1.0},
        {"kind": "vibrato", "hole": 6, "breath": "blow", "rate": 4.5, "depth": 30, "dur": 1.0},
    ]
    for h, depth in [(1, -1), (2, -1), (2, -2), (3, -1), (3, -2), (3, -3), (4, -1), (6, -1)]:
        events.append({"kind": "bend", "hole": h, "breath": "draw", "bend": depth})
    return events


def _segments(events, rng, key="C", gap_sec=0.08, tuning=0.0) -> list[dict]:
    """Expands events into labelled pitch segments (midi trajectories are linear per segment)."""
    segs, t = [], 0.10
    gap = lambda: {"label": "silence", "dur": gap_sec}
    segs.append({"label": "silence", "dur": t})
    for ev in events:
        h, b = ev["hole"], ev["breath"]
        nat = reed_midi(h, b, key=key) + tuning + rng.uniform(-0.05, 0.05)  # player intonation, ±5 cents
        note = {"hole": h, "breath": b, "gain": rng.uniform(0.25, 1.0), "weak_fundamental": b == "draw" and h <= 4}
        if ev["kind"] == "steady":
            segs.append({**note, "label": "steady", "dur": ev["dur"], "m0": nat, "m1": nat, "bend": 0})
        elif ev["kind"] == "vibrato":
            segs.append({**note, "label": "vibrato", "dur": ev["dur"], "m0": nat, "m1": nat, "bend": 0,
                         "vib_rate": ev["rate"], "vib_depth": ev["depth"] / 100.0})
        else:
            tgt = reed_midi(h, b, ev["bend"], key) + tuning + rng.uniform(-0.12, 0.08)  # held bend lands -12..+8 cents off
            if "reach_cents" in ev:  # an incomplete bend attempt
                tgt = nat + ev["reach_cents"] / 100.0
            segs += [
                {**note, "label": "steady", "dur": 0.15, "m0": nat, "m1": nat, "bend": 0},
                {**note, "label": "bend_glide", "dur": 0.10 + 0.03 * -ev["bend"], "m0": nat, "m1": tgt, "bend": None},
                {**note, "label": "bend_hold", "dur": 0.50, "m0": tgt, "m1": tgt, "bend": ev["bend"]},
                {**note, "label": "bend_glide", "dur": 0.10, "m0": tgt, "m1": nat, "bend": None},
                {**note, "label": "steady", "dur": 0.12, "m0": nat, "m1": nat, "bend": 0},
            ]
        segs.append(gap())
    for s in segs:
        s["start"] = t
        t += s["dur"]
        s["end"] = t
    return segs


def _lowpass_noise(n, cutoff, rng):
    spec = np.fft.rfft(rng.standard_normal(n))
    f = np.fft.rfftfreq(n, 1 / SR)
    spec /= np.sqrt(1 + (f / cutoff) ** 4)  # 2nd-order-ish rolloff
    out = np.fft.irfft(spec, n)
    return out / (np.abs(out).max() + 1e-12)


def render(seed: int = 7, events=None, key="C", tuning_cents=0.0, gap_sec=0.08):
    """tuning_cents shifts every reed, e.g. +7.9 for a harp tuned to A=442."""
    rng = np.random.default_rng(seed)
    segs = _segments(score() if events is None else events, rng, key, gap_sec, tuning_cents / 100.0)
    n = int(np.ceil(segs[-1]["end"] * SR))
    t = np.arange(n) / SR
    midi = np.full(n, np.nan)
    gain = np.zeros(n)
    weak = np.zeros(n, bool)
    for s in segs:
        if s["label"] == "silence":
            continue
        i0, i1 = int(s["start"] * SR), int(s["end"] * SR)
        u = (t[i0:i1] - s["start"]) / s["dur"]
        m = s["m0"] + (s["m1"] - s["m0"]) * u
        if "vib_rate" in s:
            m = m + s["vib_depth"] * np.sin(2 * np.pi * s["vib_rate"] * (t[i0:i1] - s["start"]))
        midi[i0:i1] = m
        gain[i0:i1] = s["gain"]
        weak[i0:i1] = s["weak_fundamental"]

    voiced = ~np.isnan(midi)
    # Per-note amplitude envelope: 15 ms attack, then a release decaying linearly in dB
    # (0 to -40 dB over 150 ms, like a real reed). Measured on a real C harp, a note's tail is
    # dominated by its even harmonics (H2 17-23 dB above H1, H3 down), so it is nearly periodic
    # at half the period and YIN reads it an octave up 18-21 dB below the note's peak. Here the
    # odd harmonics fade between -12 and -24 dB of the release.
    env = voiced.astype(float)
    odd = np.ones(n)  # extra release fade for odd harmonics
    release = np.zeros(n, bool)
    d = np.diff(voiced.astype(int), prepend=0, append=0)
    for a, b in zip(np.flatnonzero(d == 1), np.flatnonzero(d == -1)):
        wa, wr = min(int(0.015 * SR), b - a), min(int(0.150 * SR), b - a)
        env[a:a + wa] *= np.linspace(0, 1, wa)
        rel_db = np.linspace(0, -40, wr)
        env[b - wr:b] *= 10 ** (rel_db / 20)
        odd[b - wr:b] = np.clip((rel_db + 24) / 12, 0, 1) ** 2
        release[b - wr:b] = True
    env *= gain

    f0 = np.where(voiced, A4 * 2 ** ((np.nan_to_num(midi, nan=69.0) - 69) / 12), 0.0)
    phase = 2 * np.pi * np.cumsum(f0) / SR
    tone = np.zeros(n)
    for k in range(1, 21):
        amp = 1.0 / k ** 1.1
        if k == 1:
            amp = np.where(weak, 0.55, 1.0)  # 2nd harmonic louder than the fundamental on low draws
        elif k == 2:
            amp = np.where(weak, 1.0, 0.5)
        if k % 2:
            amp = amp * odd
        alias = (k * f0 < 16000).astype(float)
        tone += amp * alias * np.sin(k * phase + rng.uniform(0, 2 * np.pi))
    tone /= np.abs(tone).max()

    rumble = _lowpass_noise(n, 100.0, rng)        # breath/wind noise, mostly < 150 Hz
    hiss = rng.standard_normal(n) / 4
    signal = env * (tone + 0.30 * rumble + 0.02 * hiss)
    signal *= 10 ** (-9 / 20) / np.abs(signal).max()  # peak -9 dBFS
    signal += 10 ** (-60 / 20) * rng.standard_normal(n)  # room noise floor, -60 dBFS RMS

    # Frame truth at hop centres (same timing convention the analyzer reports).
    centers = (np.arange(n // HOP) * HOP + HOP // 2)
    seg_at = np.searchsorted([s["end"] for s in segs], centers / SR, side="right")
    frames = {"t": [], "midi": [], "label": [], "hole": [], "breath": [], "bend": []}
    for c, si in zip(centers, seg_at):
        s = segs[min(si, len(segs) - 1)]
        frames["t"].append(c / SR)
        frames["midi"].append(None if np.isnan(midi[c]) else float(midi[c]))
        frames["label"].append("release" if release[c] and s["label"] != "silence" else s["label"])
        frames["hole"].append(s.get("hole"))
        frames["breath"].append(s.get("breath"))
        frames["bend"].append(s.get("bend"))
    boundaries = sorted({s["start"] for s in segs} | {s["end"] for s in segs})
    truth = {"sample_rate": SR, "hop": HOP, "key": key, "seed": seed, "boundaries_sec": boundaries,
             "segments": [{k: v for k, v in s.items() if k not in ("gain",)} for s in segs], "frames": frames}
    return signal.astype(np.float32), truth


def write_wav(path: Path, signal: np.ndarray) -> None:
    with wave.open(str(path), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(SR)
        w.writeframes((np.clip(signal, -1, 1) * 32767).astype("<i2").tobytes())


def write(out_dir: Path, seed: int = 7) -> tuple[Path, Path]:
    out_dir.mkdir(parents=True, exist_ok=True)
    signal, truth = render(seed)
    wav, js = out_dir / "harp_c.wav", out_dir / "harp_c.truth.json"
    write_wav(wav, signal)
    js.write_text(json.dumps(truth))
    return wav, js


if __name__ == "__main__":
    for p in write(Path(sys.argv[1] if len(sys.argv) > 1 else "out")):
        print(p)
