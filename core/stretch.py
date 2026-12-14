"""Slow a recording down (or speed it up) without changing its pitch, for jamming at 0.5x-1.25x.

Rendered once per file and rate, off the audio thread: ffmpeg decodes any format to 48 kHz
stereo and RubberBand's R3 engine stretches it. f0craft-rt plays the result with its
playback_rate set, so its song clock and takes stay on the original timeline.

    python -m core.stretch      # self-check: pitch kept, length scaled
"""

from __future__ import annotations

import subprocess
import tempfile
from pathlib import Path

RATES = (0.5, 1.25)  # slowest, fastest


def stretch(src: Path, dst: Path, rate: float) -> None:
    """Write src played at `rate` (0.5 = half speed, twice as long) to dst as 48 kHz stereo WAV."""
    if not RATES[0] <= rate <= RATES[1]:
        raise ValueError(f"rate must be {RATES[0]} to {RATES[1]}")
    with tempfile.TemporaryDirectory(dir=dst.parent) as tmp:  # beside dst: the final rename can't cross devices
        wav = Path(tmp) / "in.wav"
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", str(src), "-ar", "48000", "-ac", "2", str(wav)],
                       check=True, capture_output=True)
        out = Path(tmp) / "out.wav"
        subprocess.run(["rubberband", "-3", "-q", "-T", f"{rate}", str(wav), str(out)], check=True,
                       capture_output=True)
        out.replace(dst)


if __name__ == "__main__":
    import numpy as np
    import soundfile as sf

    sr = 48000
    t = np.arange(int(2.0 * sr)) / sr
    tone = sum(0.2 / k * np.sin(2 * np.pi * 440 * k * t) for k in (1, 2, 3))  # A4 with two harmonics
    with tempfile.TemporaryDirectory() as tmp:
        src, dst = Path(tmp) / "a.wav", Path(tmp) / "b.wav"
        sf.write(src, tone, sr)
        for rate in (0.5, 0.75, 1.25):
            stretch(src, dst, rate)
            y, ysr = sf.read(dst)
            assert ysr == sr and y.ndim == 2
            assert abs(len(y) / sr - 2.0 / rate) < 0.01 * 2.0 / rate, len(y)
            mid = y[len(y) // 4: 3 * len(y) // 4, 0]
            spec = np.abs(np.fft.rfft(mid * np.hanning(len(mid)), 8 * len(mid)))
            k = int(np.argmax(spec))
            a, b, c = spec[k - 1: k + 2]
            f = (k + 0.5 * (a - c) / (a - 2 * b + c)) * sr / (8 * len(mid))
            assert abs(1200 * np.log2(f / 440)) < 5, f
    print("ok")
