"""Stem separation (Demucs htdemucs) then note transcription per stem. Runs in its own Python
3.11 environment: Basic Pitch 0.4 pins TensorFlow < 2.15.1, which has no 3.12 wheels. The
pipeline calls it as a subprocess:

    .venv-ml/bin/python core/analysis/transcription_worker.py SONG.wav [STEM_DIR] > stems.json

Prints {stem: {"level_db": stem RMS relative to the mix, "notes": [...] or null, "algorithm"}}.
Notes are null for drums (not pitched) and for stems quieter than SILENT_STEM_DB (nothing to
transcribe, only separation leakage).

Bass and the other instruments are transcribed by Basic Pitch (ICASSP 2022). Each note: start/end
seconds, MIDI pitch, mean frame activation (0..1) and per-frame pitch bends in 1/3-semitone bins.
Basic Pitch normalises its input, so it also hears the leakage in a stem's quiet stretches (a
vocal stem before the singer comes in): notes where the stem is GATE_DB under its own usual
level are dropped.

The "other" stem is split again by the six-source model (htdemucs_6s) into guitar, piano and
what is left (split_other). That model's piano is weak and each of the three hears some of the
others, so a note found in two of them is kept only in the one louder there (own_notes), and a
part is kept only if at least OWN_SHARE of its notes are its own. On train.mp3: guitar keeps
97% of its notes, the rest 58%, piano 35% (dropped: it was guitar leaking).

A voice sings one note at a time, so the vocal stem is tracked by pYIN (a monophonic pitch
tracker) instead, and its pitch curve cut into notes (vocal_notes). On train.mp3 this covers
97% of the sung frames, where Basic Pitch covered 60%, and keeps each note's pitch curve at
11.6 ms. Those notes carry "cents" (the curve against the note's pitch, one per "hop" seconds)
and a "velocity" from the stem's loudness; their "amplitude" is pYIN's mean voicing probability.

With STEM_DIR, the four stems are also written there as STEM.wav (44.1 kHz stereo, 16-bit), for
chord recognition on the harmonic parts. Progress goes to stderr as lines "@progress STAGE
FRACTION" (separating 0..1, splitting 0..1, then transcribing_STEM), among the model libraries'
own output. Standard library + the model packages only: this file must not import project code.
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
PITCHED = {"bass", "other", "vocals", "guitar", "piano"}
SPLIT = ("guitar", "piano", "other")  # what htdemucs_6s makes of the "other" stem
OWN_SHARE = 0.5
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
    stage = "separating"
    @staticmethod
    def tqdm(items, **_):
        items = list(items)
        for i, item in enumerate(items):
            yield item
            report(_Steps.stage, (i + 1) / len(items))


def separate(x: np.ndarray, name: str = "htdemucs", stage: str = "separating") -> dict[str, np.ndarray]:
    import demucs.apply
    import torch
    from demucs.apply import apply_model
    from demucs.pretrained import get_model

    demucs.apply.tqdm = _Steps  # ponytail: tied to demucs 4.0.1's internals; use its callback once released

    _Steps.stage = stage
    model = get_model(name).eval()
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
    stems = {src: out[i].cpu().numpy() for i, src in enumerate(model.sources)}
    del model, out
    torch.cuda.empty_cache()
    return stems


def split_other(other: np.ndarray) -> dict[str, np.ndarray]:
    """Guitar, piano and the rest, from the four-source model's "other" stem: so the three add up
    to that stem, with no drums, bass or vocals in them."""
    stems = separate(other, "htdemucs_6s", "splitting")
    return {k: stems[k] for k in SPLIT}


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


def own_notes(parts: dict[str, tuple[list, np.ndarray]]) -> dict[str, list]:
    """{part: (Basic Pitch events, frame dB)} -> {part: events}: a note that another part also has
    (same pitch, overlapping by half the shorter) stays only in the part louder over it."""
    def loud(db, s, e):
        a = int(s * SR / HOP)
        return float(db[a:max(int(e * SR / HOP), a + 1)].mean())
    out = {}
    for name, (events, db) in parts.items():
        out[name] = [ev for ev in events if not any(
            loud(db2, ev[0], ev[1]) > loud(db, ev[0], ev[1]) and any(
                q[2] == ev[2] and min(ev[1], q[1]) - max(ev[0], q[0]) > 0.5 * min(ev[1] - ev[0], q[1] - q[0]) for q in ev2)
            for other, (ev2, db2) in parts.items() if other != name)]
    return out


PYIN_SR, PYIN_HOP = 22050, 256  # pYIN's own rate; one frame per 11.6 ms
SPLIT_ST, HOLD_FRAMES = 0.75, 4   # a new note where the pitch leaves the note by this, this long
MIN_NOTE_SEC = 0.08
SHORT_SEC, SHORT_MIN_VOICING = 0.15, 0.15  # short notes pYIN isn't sure of are scoops and breaths


def segment(midi: np.ndarray, on: np.ndarray) -> list[tuple[int, int]]:
    """Frame ranges [a, b) of notes in a pitch curve (MIDI, NaN unvoiced): a note runs while `on`,
    and splits where the pitch leaves the note's median by SPLIT_ST for HOLD_FRAMES frames that
    agree with each other (a new note, not vibrato or a slide's passing pitches)."""
    notes, i, n = [], 0, len(midi)
    while i < n:
        if not on[i]:
            i += 1
            continue
        j, cur = i, [midi[i]]
        while j + 1 < n and on[j + 1]:
            c = np.median(cur)
            ahead = midi[j + 1:j + 1 + HOLD_FRAMES]
            if (abs(midi[j + 1] - c) > SPLIT_ST and len(ahead) == HOLD_FRAMES and on[j + 1:j + 1 + HOLD_FRAMES].all()
                    and np.all(np.abs(ahead - c) > SPLIT_ST) and np.ptp(ahead) < 2 * SPLIT_ST):
                break
            j += 1
            cur.append(midi[j])
        if (j + 1 - i) * PYIN_HOP / PYIN_SR >= MIN_NOTE_SEC:
            notes.append((i, j + 1))
        i = j + 1
    return notes


def vocal_notes(audio: np.ndarray) -> list[dict]:
    import librosa

    y = librosa.resample(audio.mean(0), orig_sr=SR, target_sr=PYIN_SR)
    f0, _, prob = librosa.pyin(y, fmin=65.0, fmax=1100.0, sr=PYIN_SR, frame_length=2048, hop_length=PYIN_HOP)
    db = 20 * np.log10(librosa.feature.rms(y=y, frame_length=2048, hop_length=PYIN_HOP)[0][:len(f0)] + 1e-9)
    loud = np.percentile(db, 95)
    midi = 12 * np.log2(np.where(np.isfinite(f0), f0, 1.0) / 440.0) + 69
    midi[~np.isfinite(f0)] = np.nan
    hop = PYIN_HOP / PYIN_SR
    out = []
    for a, b in segment(midi, np.isfinite(midi) & (db > loud - GATE_DB)):
        voicing = float(prob[a:b].mean())
        if (b - a) * hop < SHORT_SEC and voicing < SHORT_MIN_VOICING:
            continue
        pitch = int(round(float(np.median(midi[a:b]))))
        out.append({"start": a * hop, "end": b * hop, "pitch": pitch, "amplitude": voicing, "bends": [],
                    "velocity": int(np.clip(round(127 + 3 * (float(db[a:b].max()) - loud)), 20, 127)),
                    "cents": [round(float(m - pitch) * 100, 1) for m in midi[a:b]], "hop": hop})
    return out


def main() -> None:
    x = decode_stereo(sys.argv[1])
    report("separating", 0.0)
    with contextlib.redirect_stdout(sys.stderr):  # model libraries print progress; stdout carries the JSON
        stems = separate(x)
        if len(sys.argv) > 2:
            for name, audio in stems.items():
                sf.write(Path(sys.argv[2]) / f"{name}.wav", audio.T, SR, subtype="PCM_16")
        mix_db = rms_db(x)
        if rms_db(stems["other"]) - mix_db > SILENT_STEM_DB:
            report("splitting", 0.0)
            other = stems.pop("other")
            vocals = stems.pop("vocals")
            stems |= split_other(other) | {"vocals": vocals}  # transcribed in this order
        from basic_pitch.inference import Model, predict
        from basic_pitch import ICASSP_2022_MODEL_PATH

        model = Model(ICASSP_2022_MODEL_PATH)
        result, split = {}, {}
        with tempfile.TemporaryDirectory() as tmp:
            for name, audio in stems.items():
                level = rms_db(audio) - mix_db
                result[name] = {"level_db": round(level, 1), "notes": None,
                                "algorithm": "librosa_pyin" if name == "vocals" else "basic_pitch_icassp_2022"}
                if name not in PITCHED or level <= SILENT_STEM_DB:
                    continue
                report(f"transcribing_{name}", 0.0)
                if name == "vocals":
                    result[name]["notes"] = vocal_notes(audio)
                    continue
                wav = Path(tmp) / f"{name}.wav"
                sf.write(wav, audio.T, SR, subtype="FLOAT")
                db = frame_db(audio)
                events = audible(predict(wav, model)[2], db)
                if name in SPLIT:
                    split[name] = (events, db)
                else:
                    result[name]["notes"] = events
        for name, events in own_notes(split).items():
            if len(events) >= OWN_SHARE * len(split[name][0]):
                result[name]["notes"] = events
        for r in result.values():
            if r["notes"] and r["algorithm"] == "basic_pitch_icassp_2022":
                r["notes"] = [{"start": float(s), "end": float(e), "pitch": int(p), "amplitude": float(a),
                               "bends": [int(b) for b in bends] if bends is not None else []}
                              for s, e, p, a, bends in r["notes"]]
    json.dump(result, sys.stdout)


def _check() -> None:
    quiet = np.full(300, -75.0)
    quiet[100:] = -15.0  # silent first second, then singing
    assert audible([(0.2, 0.5, 60, 0.9, None), (1.5, 2.0, 62, 0.5, None)], quiet) == [(1.5, 2.0, 62, 0.5, None)]
    # Two sung notes with vibrato and a one-frame glitch, a gap, then a note going half a tone flat: three notes.
    t = np.arange(60)
    curve = np.r_[60 + 0.4 * np.sin(t / 3), 62 + 0.4 * np.sin(t / 3), [np.nan] * 5, np.linspace(64, 63.5, 60)]
    curve[20] = 67
    assert segment(curve, np.isfinite(curve)) == [(0, 60), (60, 120), (125, 185)], segment(curve, np.isfinite(curve))
    # The same C in guitar (loud) and piano (quiet leakage): only guitar keeps it; piano's own E stays.
    loud_db, quiet_db = np.full(300, -10.0), np.full(300, -30.0)
    c, e = (0.5, 1.0, 60, 0.8, None), (2.0, 2.5, 64, 0.8, None)
    assert own_notes({"guitar": ([c], loud_db), "piano": ([c, e], quiet_db)}) == {"guitar": [c], "piano": [e]}


if __name__ == "__main__":
    _check() if sys.argv[1:] == ["--check"] else main()
