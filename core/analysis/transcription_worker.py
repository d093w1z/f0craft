"""Stem separation (Demucs htdemucs) then note transcription (Basic Pitch, ICASSP 2022) per
stem. Runs in its own Python 3.11 environment: Basic Pitch 0.4 pins TensorFlow < 2.15.1,
which has no 3.12 wheels. The pipeline calls it as a subprocess:

    .venv-ml/bin/python core/analysis/transcription_worker.py SONG.wav [STEM_DIR] > stems.json

Prints {stem: {"level_db": stem RMS relative to the mix, "notes": [...] or null}}. Notes are
null for drums (not pitched) and for stems quieter than SILENT_STEM_DB (nothing to transcribe,
only separation leakage). Each note: start/end seconds, MIDI pitch, mean frame activation
(0..1) and per-frame pitch bends in 1/3-semitone bins. With STEM_DIR, each stem is also written
there as STEM.wav (44.1 kHz stereo, 16-bit), for chord recognition on the harmonic parts.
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


def decode_stereo(path: str) -> np.ndarray:
    raw = subprocess.run(["ffmpeg", "-v", "error", "-i", path, "-f", "f32le", "-ac", "2", "-ar", str(SR), "-"],
                         check=True, capture_output=True).stdout
    return np.frombuffer(raw, dtype=np.float32).reshape(-1, 2).T.copy()


def separate(x: np.ndarray) -> dict[str, np.ndarray]:
    import torch
    from demucs.apply import apply_model
    from demucs.pretrained import get_model

    model = get_model("htdemucs").eval()
    wav = torch.from_numpy(x)
    ref = wav.mean(0)
    wav = (wav - ref.mean()) / (ref.std() + 1e-8)  # demucs' own normalisation, undone below
    with torch.no_grad():
        try:
            out = apply_model(model, wav[None], device="cuda" if torch.cuda.is_available() else "cpu", progress=False)
        except RuntimeError as e:  # CUDA out of memory (the GPU is shared): same model on the CPU, ~10x slower
            print(f"demucs: GPU failed ({type(e).__name__}), separating on CPU", file=sys.stderr)
            model.cpu()
            torch.cuda.empty_cache()
            out = apply_model(model, wav[None], device="cpu", progress=False)
    out = out[0] * (ref.std() + 1e-8) + ref.mean()
    return {name: out[i].cpu().numpy() for i, name in enumerate(model.sources)}


def rms_db(x: np.ndarray) -> float:
    return float(20 * np.log10(np.sqrt(np.mean(x ** 2)) + 1e-12))


def main() -> None:
    x = decode_stereo(sys.argv[1])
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
                    wav = Path(tmp) / f"{name}.wav"
                    sf.write(wav, audio.T, SR, subtype="FLOAT")
                    _, _, events = predict(wav, model)
                    notes = [{"start": float(s), "end": float(e), "pitch": int(p), "amplitude": float(a),
                              "bends": [int(b) for b in bends] if bends is not None else []}
                             for s, e, p, a, bends in events]
                result[name] = {"level_db": round(level, 1), "notes": notes}
    json.dump(result, sys.stdout)


if __name__ == "__main__":
    main()
