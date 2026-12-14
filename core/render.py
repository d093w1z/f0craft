"""Guide audio for a track: its notes played by a plain synth, for songs that have no recording.

Each note is a few harmonics under an attack/decay/release envelope, at the note's exact pitch
(pitch_midi + cents_offset) and timing, louder with velocity. It is a reference to play along
with, not an imitation of any instrument.
"""

from __future__ import annotations

import wave
from pathlib import Path

import numpy as np

from core.schema.umds import Track

SR = 48000
PARTIALS = (1.0, 0.45, 0.25, 0.12, 0.06)
ATTACK, RELEASE = 0.008, 0.08  # seconds


def render(track: Track, sr: int = SR, tail: float = 0.5) -> np.ndarray:
    """Mono float32 at `sr`, peak 0.5."""
    end = max((n.start_sec + n.duration_sec for n in track.notes), default=0.0)
    out = np.zeros(int((end + tail) * sr) + 1, np.float32)
    for n in track.notes:
        f0 = 440.0 * 2 ** ((n.pitch_midi + n.cents_offset / 100 - 69) / 12)
        dur = max(n.duration_sec, 0.05)
        t = np.arange(int((dur + RELEASE) * sr)) / sr
        env = np.minimum(1.0, t / ATTACK) * np.exp(-1.2 * t)  # quick attack, gentle decay
        env *= np.clip((dur + RELEASE - t) / RELEASE, 0, 1)    # release after the note ends
        tone = sum(a * np.sin(2 * np.pi * f0 * (k + 1) * t) for k, a in enumerate(PARTIALS) if f0 * (k + 1) < sr / 2)
        i = int(n.start_sec * sr)
        seg = (tone * env * (0.35 + 0.65 * (n.velocity or 90) / 127)).astype(np.float32)
        out[i:i + len(seg)] += seg[:len(out) - i]
    peak = float(np.abs(out).max())
    return out * (0.5 / peak) if peak > 0 else out


def write_wav(path: Path, signal: np.ndarray, sr: int = SR) -> None:
    with wave.open(str(path), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(sr)
        w.writeframes((np.clip(signal, -1, 1) * 32767).astype("<i2").tobytes())


if __name__ == "__main__":
    tr = Track.model_validate({"track_id": "t", "role": "melody", "instrument": "x", "provenance": "human_verified",
                               "notes": [{"note_id": "a", "pitch_midi": 69, "cents_offset": 0, "start_sec": 0.5,
                                          "duration_sec": 0.5, "confidence": 1, "source": "t"}]}, strict=False)
    x = render(tr)
    assert len(x) == int(1.5 * SR) + 1 and abs(np.abs(x).max() - 0.5) < 1e-6
    assert np.abs(x[: int(0.49 * SR)]).max() == 0 and np.abs(x[int(0.6 * SR):int(0.7 * SR)]).max() > 0.1
    spec = np.abs(np.fft.rfft(x[int(0.5 * SR):int(0.9 * SR)]))
    assert abs(np.argmax(spec) * SR / (2 * len(spec) - 2) - 440) < 5  # the fundamental is A4
    print("ok")
