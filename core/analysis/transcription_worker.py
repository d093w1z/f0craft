"""Stem separation (Demucs htdemucs) then note transcription (Basic Pitch, ICASSP 2022) per
stem. Runs in its own Python 3.11 environment: Basic Pitch 0.4 pins TensorFlow < 2.15.1,
which has no 3.12 wheels. The pipeline calls it as a subprocess:

    .venv-ml/bin/python core/analysis/transcription_worker.py SONG.wav [STEM_DIR] > stems.json

Prints {stem: {"level_db": stem RMS relative to the mix, "notes": [...] or null}}. Notes are
null for drums (not pitched) and for stems quieter than SILENT_STEM_DB (nothing to transcribe,
only separation leakage). Basic Pitch normalises its input, so it also hears the leakage in a
stem's quiet stretches (a vocal stem before the singer comes in): notes where the stem is
GATE_DB under its own usual level are dropped. A voice sings one note at a time, so on the
vocal stem a note mostly covered by a stronger one (a harmonic, a backing double) is dropped. Each note: start/end seconds, MIDI pitch, mean frame activation
(0..1) and per-frame pitch bends in 1/3-semitone bins. With STEM_DIR, each stem is also written
there as STEM.wav (44.1 kHz stereo, 16-bit), for chord recognition on the harmonic parts.
Progress goes to stderr as lines "@progress STAGE FRACTION" (separating 0..1, then
transcribing STEM), among the model libraries' own output.
Standard library + the model packages only: this file must not import project code.
"""

import contextlib
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

os.environ.setdefault("TF_CPP_MIN_LOG_LEVEL", "3")

import numpy as np  # noqa: E402
import soundfile as sf  # noqa: E402

SR = 44100  # htdemucs sample rate
SILENT_STEM_DB = -40.0
PITCHED = {"bass", "other", "vocals"}
GATE_DB = 30.0  # on train.mp3, leaked notes sit 40+ dB under the stem's level, sung ones within 25
HOP = 441       # 10 ms at SR


def decode_stereo(path: str) -> np.ndarray:
    raw = subprocess.run(["ffmpeg", "-v", "error", "-i", path, "-f", "f32le", "-ac", "2", "-ar", str(SR), "-"],
                         check=True, capture_output=True).stdout
    return np.frombuffer(raw, dtype=np.float32).reshape(-1, 2).T.copy()


def report(stage: str, fraction: float) -> None:
    print(f"@progress {stage} {fraction:.3f}", file=sys.__stderr__, flush=True)


class _Steps:
    """Stands in for the tqdm module inside demucs.apply: demucs 4.0.1 has no progress callback,
    only a tqdm bar over its segments; this reports the same steps instead of drawing a bar."""
    @staticmethod
    def tqdm(items, **_):
        items = list(items)
        for i, item in enumerate(items):
            yield item
            report("separating", (i + 1) / len(items))


def separate(x: np.ndarray) -> dict[str, np.ndarray]:
    import demucs.apply
    import torch
    from demucs.apply import apply_model
    from demucs.pretrained import get_model

    demucs.apply.tqdm = _Steps  # ponytail: tied to demucs 4.0.1's internals; use its callback once released

    model = get_model("htdemucs").eval()
    wav = torch.from_numpy(x)
    ref = wav.mean(0)
    wav = (wav - ref.mean()) / (ref.std() + 1e-8)  # demucs' own normalisation, undone below
    with torch.no_grad():
        try:
            out = apply_model(model, wav[None], device="cuda" if torch.cuda.is_available() else "cpu", progress=True)
        except RuntimeError as e:  # CUDA out of memory (the GPU is shared): same model on the CPU, ~10x slower
            print(f"demucs: GPU failed ({type(e).__name__}), separating on CPU", file=sys.stderr)
            model.cpu()
            torch.cuda.empty_cache()
            out = apply_model(model, wav[None], device="cpu", progress=True)
    out = out[0] * (ref.std() + 1e-8) + ref.mean()
    return {name: out[i].cpu().numpy() for i, name in enumerate(model.sources)}


def rms_db(x: np.ndarray) -> float:
    return float(20 * np.log10(np.sqrt(np.mean(x ** 2)) + 1e-12))


def frame_db(audio: np.ndarray) -> np.ndarray:
    """Stem loudness per 10 ms frame, dB, from a (channels, samples) array."""
    x = audio.mean(0)
    n = len(x) // HOP
    return 20 * np.log10(np.sqrt((x[:n * HOP].reshape(n, HOP) ** 2).mean(1)) + 1e-9)


def audible(events: list, db: np.ndarray) -> list:
    """Basic Pitch events (start, end, ...) where the stem is within GATE_DB of its usual level
    (95th percentile of its frames)."""
    floor = np.percentile(db, 95) - GATE_DB
    keep = []
    for ev in events:
        a = int(ev[0] * SR / HOP)
        if db[a:max(int(ev[1] * SR / HOP), a + 1)].max(initial=-200.0) > floor:
            keep.append(ev)
    return keep


def one_at_a_time(events: list) -> list:
    """Strongest first; a note is dropped if a kept note covers over half of it."""
    kept = []
    for ev in sorted(events, key=lambda e: -e[3]):
        own = ev[1] - ev[0]
        if all(min(ev[1], k[1]) - max(ev[0], k[0]) <= own / 2 for k in kept):
            kept.append(ev)
    return sorted(kept, key=lambda e: e[0])


def main() -> None:
    x = decode_stereo(sys.argv[1])
    report("separating", 0.0)
    with contextlib.redirect_stdout(sys.stderr):  # model libraries print progress; stdout carries the JSON
        stems = separate(x)
        if len(sys.argv) > 2:
            for name, audio in stems.items():
                sf.write(Path(sys.argv[2]) / f"{name}.wav", audio.T, SR, subtype="PCM_16")
        from basic_pitch.inference import Model, predict
        from basic_pitch import ICASSP_2022_MODEL_PATH

        model = Model(ICASSP_2022_MODEL_PATH)
        result, mix_db = {}, rms_db(x)
        with tempfile.TemporaryDirectory() as tmp:
            for name, audio in stems.items():
                level = rms_db(audio) - mix_db
                notes = None
                if name in PITCHED and level > SILENT_STEM_DB:
                    report(f"transcribing_{name}", 0.0)
                    wav = Path(tmp) / f"{name}.wav"
                    sf.write(wav, audio.T, SR, subtype="FLOAT")
                    _, _, events = predict(wav, model)
                    events = audible(events, frame_db(audio))
                    if name == "vocals":
                        events = one_at_a_time(events)
                    notes = [{"start": float(s), "end": float(e), "pitch": int(p), "amplitude": float(a),
                              "bends": [int(b) for b in bends] if bends is not None else []}
                             for s, e, p, a, bends in events]
                result[name] = {"level_db": round(level, 1), "notes": notes}
    json.dump(result, sys.stdout)


def _check() -> None:
    quiet = np.full(300, -75.0)
    quiet[100:] = -15.0  # silent first second, then singing
    assert audible([(0.2, 0.5, 60, 0.9, None), (1.5, 2.0, 62, 0.5, None)], quiet) == [(1.5, 2.0, 62, 0.5, None)]
    lead, ghost, next_ = (0.0, 1.0, 64, 0.8, None), (0.1, 0.9, 52, 0.4, None), (0.9, 1.5, 59, 0.6, None)
    assert one_at_a_time([ghost, next_, lead]) == [lead, next_]


if __name__ == "__main__":
    _check() if sys.argv[1:] == ["--check"] else main()
