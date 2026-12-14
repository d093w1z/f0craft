"""Synthetic diatonic-harmonica test signals with frame-level ground truth.

Not a physical reed model: harmonic stacks whose f0 follows a known trajectory,
plus the failure modes the spec calls out — breath rumble below 150 Hz,
broadband hiss, and low draw notes whose 2nd harmonic is louder than the
fundamental (octave-jump bait).

    python experiments/02-harmonica-pitch/synth.py OUT_DIR    # writes harp_c.wav + harp_c.truth.json
"""

from __future__ import annotations

import json
import sys
import wave
from pathlib import Path

import numpy as np

SR = 48000
HOP = 256
A4 = 440.0

# C harp (C4 = 60). Bends: (hole, breath) -> available depths.
BLOW = [60, 64, 67, 72, 76, 79, 84, 88, 91, 96]
DRAW = [62, 67, 71, 74, 77, 81, 83, 86, 89, 93]


def reed_midi(hole: int, breath: str, bend: int = 0) -> int:
    return (BLOW if breath == "blow" else DRAW)[hole - 1] + bend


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


def _segments(events, rng) -> list[dict]:
    """Expands events into labelled pitch segments (midi trajectories are linear per segment)."""
    segs, t = [], 0.10
    gap = lambda: {"label": "silence", "dur": 0.08}
    segs.append({"label": "silence", "dur": t})
    for ev in events:
        h, b = ev["hole"], ev["breath"]
        nat = reed_midi(h, b) + rng.uniform(-0.05, 0.05)  # player intonation, ±5 cents
        note = {"hole": h, "breath": b, "gain": rng.uniform(0.25, 1.0), "weak_fundamental": b == "draw" and h <= 4}
        if ev["kind"] == "steady":
            segs.append({**note, "label": "steady", "dur": ev["dur"], "m0": nat, "m1": nat, "bend": 0})
        elif ev["kind"] == "vibrato":
            segs.append({**note, "label": "vibrato", "dur": ev["dur"], "m0": nat, "m1": nat, "bend": 0,
                         "vib_rate": ev["rate"], "vib_depth": ev["depth"] / 100.0})
        else:
            tgt = reed_midi(h, b, ev["bend"]) + rng.uniform(-0.12, 0.08)  # held bend lands -12..+8 cents off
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


def render(seed: int = 7):
    rng = np.random.default_rng(seed)
    segs = _segments(score(), rng)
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
    # Per-note amplitude envelope: 15 ms attack, 25 ms release.
    env = voiced.astype(float)
    d = np.diff(voiced.astype(int), prepend=0, append=0)
    for a, b in zip(np.flatnonzero(d == 1), np.flatnonzero(d == -1)):
        wa, wr = min(int(0.015 * SR), b - a), min(int(0.025 * SR), b - a)
        env[a:a + wa] *= np.linspace(0, 1, wa)
        env[b - wr:b] *= np.linspace(1, 0, wr)
    env *= gain

    f0 = np.where(voiced, A4 * 2 ** ((np.nan_to_num(midi, nan=69.0) - 69) / 12), 0.0)
    phase = 2 * np.pi * np.cumsum(f0) / SR
    tone = np.zeros(n)
    for k in range(1, 21):
        amp = 1.0 / k ** 1.1
        if k == 1:
            amp = np.where(weak, 0.55, 1.0)       # 2nd harmonic louder than the fundamental
        elif k == 2:
            amp = np.where(weak, 1.0, 0.5)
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
        frames["label"].append(s["label"])
        frames["hole"].append(s.get("hole"))
        frames["breath"].append(s.get("breath"))
        frames["bend"].append(s.get("bend"))
    boundaries = sorted({s["start"] for s in segs} | {s["end"] for s in segs})
    truth = {"sample_rate": SR, "hop": HOP, "key": "C", "seed": seed, "boundaries_sec": boundaries,
             "segments": [{k: v for k, v in s.items() if k not in ("gain",)} for s in segs], "frames": frames}
    return signal.astype(np.float32), truth


def write(out_dir: Path, seed: int = 7) -> tuple[Path, Path]:
    out_dir.mkdir(parents=True, exist_ok=True)
    signal, truth = render(seed)
    wav, js = out_dir / "harp_c.wav", out_dir / "harp_c.truth.json"
    with wave.open(str(wav), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(SR)
        w.writeframes((np.clip(signal, -1, 1) * 32767).astype("<i2").tobytes())
    js.write_text(json.dumps(truth))
    return wav, js


if __name__ == "__main__":
    for p in write(Path(sys.argv[1] if len(sys.argv) > 1 else "out")):
        print(p)
