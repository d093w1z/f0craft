"""Offline song analysis (spec §3.3): audio file -> UMDS v1.0 document.

    python -m core.analysis.pipeline SONG.flac [-o SONG.f0c]

Stages: ffmpeg decode to mono 44.1 kHz float -> loudness, leading-silence offset, tuning ->
tempo/beats (Essentia RhythmExtractor2013, cross-checked with librosa) -> key (Essentia,
edma profile) -> stems (Demucs htdemucs) and notes per stem (Basic Pitch), both in a Python 3.11
environment (skipped if that isn't installed) -> chords on the harmonic stems, bass + other, or
the mix without stems (Chordino via the vamp host, each chord's confidence from how well
beat-synchronous chroma supports its triad; without the plugin, that chroma with major/minor
templates and Viterbi) ->
metrical-level check (harmonic rhythm) -> meter and downbeats (chord-change alignment) -> sections
(novelty on beat-synchronous features).
Every estimate carries its confidence and source.
"""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
import tempfile
import uuid
from collections.abc import Callable
from pathlib import Path

import numpy as np

from core.schema.umds import SCHEMA_VERSION, UMDSDocument

SR = 44100
TEMPO_AGREE = 0.02  # spec: trackers further apart than 2% flag half/double-time ambiguity
SILENCE_DB = -50.0  # leading-silence threshold below peak
ROOT = Path(__file__).resolve().parents[2]
ML_PYTHON = Path(os.environ.get("F0CRAFT_ML_PYTHON", ROOT / ".venv-ml/bin/python"))  # Demucs + Basic Pitch
# Basic Pitch 0.4 reports pitch bends one contour bin (1/3 semitone) sharp: a 440 Hz sine
# comes back as +1, a +33 c sine as +2. Measured; re-check if the model or package changes.
BP_BEND_OFFSET_BINS = 1


def _es():
    import essentia

    essentia.log.infoActive = False  # Essentia logs INFO to stdout by default
    import essentia.standard as es

    return es


def decode(path: Path) -> tuple[np.ndarray, dict]:
    """Mono 44.1 kHz float32 via ffmpeg (any format ffmpeg reads), plus container tags."""
    probe = json.loads(subprocess.run(
        ["ffprobe", "-v", "error", "-print_format", "json", "-show_format", "-show_streams", "-select_streams", "a:0", str(path)],
        check=True, capture_output=True, text=True).stdout)
    if not probe.get("streams"):
        raise ValueError(f"{path}: no audio stream")
    raw = subprocess.run(["ffmpeg", "-v", "error", "-i", str(path), "-ac", "1", "-ar", str(SR), "-f", "f32le", "-"],
                         check=True, capture_output=True).stdout
    tags = {k.lower(): v for k, v in probe.get("format", {}).get("tags", {}).items()}
    return np.frombuffer(raw, np.float32).copy(), {
        "title": tags.get("title") or path.stem, "artist": tags.get("artist"),
        "sample_rate": int(probe["streams"][0]["sample_rate"]),
    }


def loudness_offset_tuning(x: np.ndarray) -> tuple[float | None, float, float]:
    import librosa
    import pyloudnorm

    lufs = pyloudnorm.Meter(SR).integrated_loudness(x.astype(np.float64)) if len(x) > SR // 2 else None
    lufs = None if lufs is None or not np.isfinite(lufs) else float(lufs)
    # First 10 ms frame within SILENCE_DB of the peak.
    hop = SR // 100
    rms = np.sqrt(np.convolve(x.astype(np.float64) ** 2, np.ones(hop) / hop, mode="valid")[::hop] + 1e-20)
    loud = np.flatnonzero(20 * np.log10(rms / (rms.max() + 1e-20)) > SILENCE_DB)
    offset = float(loud[0] * hop / SR) if len(loud) else 0.0
    tuning_frac = float(librosa.estimate_tuning(y=x, sr=SR))  # fraction of a semitone
    return lufs, offset, 440.0 * 2 ** (tuning_frac / 12)


def tempo_beats(x: np.ndarray) -> tuple[dict, np.ndarray]:
    import librosa

    bpm, ticks, conf, _, _ = _es().RhythmExtractor2013(method="multifeature")(x)
    tempo = {"bpm": float(bpm), "confidence": float(np.clip(conf / 5.32, 0, 1)),  # multifeature conf is 0..5.32
             "source": "essentia_rhythm_extractor_2013", "alternatives": []}
    lr_bpm, _ = librosa.beat.beat_track(y=x, sr=SR, units="time")
    lr_bpm = float(np.atleast_1d(lr_bpm)[0])
    if lr_bpm > 0 and abs(lr_bpm - bpm) / bpm > TEMPO_AGREE:
        # Disagreement (often half/double time): keep the second reading as an alternative.
        # It gets half the primary's confidence: librosa's tracker reports none of its own.
        tempo["alternatives"].append({"bpm": lr_bpm, "confidence": round(tempo["confidence"] / 2, 3),
                                      "source": "librosa_beat_track"})
    return tempo, np.asarray(ticks, dtype=float)


def key(x: np.ndarray) -> dict:
    k, scale, strength = _es().KeyExtractor(profileType="edma", sampleRate=SR)(x)
    return {"root": k, "mode": scale, "confidence": float(np.clip(strength, 0, 1)), "source": "essentia_key_edma"}


NOTE_NAMES = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"]
CHORD_STAY = 0.70     # Viterbi self-transition per beat: expected chord length ~3 beats (half-bar changes)
CHORD_SHARPNESS = 20  # softmax temperature on template scores
BASS_WEIGHT = 0.5     # weight of the bass-chroma root match
CHORD_TRUST = 0.5     # mean chord confidence the metrical-level check needs before it re-tracks
SECTION_KERNEL_SEC = 6.5  # novelty kernel half-width: a few bars at any tempo


def chord_templates() -> tuple[np.ndarray, list[tuple[int, str]]]:
    """24 binary templates (12 major, 12 minor), unit-normalised."""
    t, labels = [], []
    for quality, third in (("maj", 4), ("min", 3)):
        for root in range(12):
            v = np.zeros(12)
            v[[root, (root + third) % 12, (root + 7) % 12]] = 1
            t.append(v / np.linalg.norm(v))
            labels.append((root, quality))
    return np.array(t), labels


def beat_chroma(x: np.ndarray, ticks: np.ndarray, tuning_hz: float) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Beat-synchronous treble (C3-C8) and bass (C1-C3) chroma from a tuning-corrected,
    log-compressed constant-Q transform. Returns (treble, bass, energy), one column per beat.
    Treble is unit-normalised; bass is scaled by its share of the energy, so a song with no
    bass line doesn't turn low-level leakage into a root vote."""
    import librosa

    hop, bpo = 512, 36
    tuning = 12 * np.log2(tuning_hz / 440.0)  # fraction of a semitone
    cqt = np.abs(librosa.cqt(x, sr=SR, hop_length=hop, fmin=librosa.note_to_hz("C1"), n_bins=7 * bpo,
                             bins_per_octave=bpo, tuning=tuning))
    cqt = np.log1p(100 * cqt)
    pcs = (np.arange(cqt.shape[0]) // (bpo // 12)) % 12  # bin -> pitch class (3 bins per semitone, centre-aligned)

    def fold(rows):
        c = np.zeros((12, cqt.shape[1]))
        np.add.at(c, pcs[rows], cqt[rows])
        return c

    bass_rows = np.arange(0, 2 * bpo)
    treble_rows = np.arange(2 * bpo, cqt.shape[0])
    frames = librosa.time_to_frames(ticks, sr=SR, hop_length=hop)
    treble = librosa.util.sync(fold(treble_rows), frames, aggregate=np.median)
    bass = librosa.util.sync(fold(bass_rows), frames, aggregate=np.median)
    energy = treble.sum(axis=0)
    tn, bn = np.linalg.norm(treble, axis=0), np.linalg.norm(bass, axis=0)
    reliability = np.clip(2 * bn / (bn + tn + 1e-9), 0, 1)  # 1 when bass is at least as strong as treble
    return treble / (tn + 1e-9), bass / (bn + 1e-9) * reliability, energy


def chord_posteriors(x: np.ndarray, ticks: np.ndarray, tuning_hz: float):
    """Per beat (column i spans ticks[i]..ticks[i+1]): the probability of each of the 24 triads
    from template matching with a bass-root bonus, the triad labels, and the beat's energy."""
    treble, bass, energy = beat_chroma(x, ticks, tuning_hz)
    # librosa.util.sync adds a segment before the first and after the last tick; keep the
    # segments between consecutive ticks only.
    treble, bass, energy = treble[:, 1:len(ticks)], bass[:, 1:len(ticks)], energy[1:len(ticks)]
    tmpl, labels = chord_templates()
    score = tmpl @ treble + BASS_WEIGHT * bass[[r for r, _ in labels]]
    prob = np.exp(CHORD_SHARPNESS * (score - score.max(axis=0)))
    return prob / prob.sum(axis=0), labels, energy


def triad_symbol(root: int, quality: str) -> str:
    return NOTE_NAMES[root] + ("m" if quality == "min" else "")


def parse_chord(symbol: str) -> tuple[str, str, str | None, int, str]:
    """Chordino label (C#m7, E/B, Bdim, Amaj7) -> (root, quality, bass, root pitch class, nearest
    triad 'maj'|'min'). Quality as the UI writes it: maj, min, min7, maj7, 7, dim, ..."""
    root = symbol[:2] if len(symbol) > 1 and symbol[1] in "#b" else symbol[:1]
    rest, _, bass = symbol[len(root):].partition("/")
    quality = "maj" if rest == "" else "min" if rest == "m" else "min" + rest[1:] if rest.startswith("m") and not rest.startswith("maj") else rest
    pc = (NOTE_NAMES.index(root[0]) + {"#": 1, "b": -1}.get(root[1:], 0)) % 12
    return root, quality, bass or None, pc, "min" if quality.startswith(("min", "dim")) else "maj"


def chordino_available() -> bool:
    try:
        import vamp

        return "nnls-chroma:chordino" in vamp.list_plugins()
    except ImportError:
        return False


def chordino_chords(x: np.ndarray, ticks: np.ndarray, tuning_hz: float) -> list[dict]:
    """Chordino (NNLS chroma, its own HMM) for the labels and boundaries. It reports no confidence,
    so each chord gets the mean beat posterior of its triad from chord_posteriors, and that
    model's best other triad as the alternative: two methods, checked against each other."""
    import vamp

    feats = vamp.collect(x.astype(np.float32), SR, "nnls-chroma:chordino")["list"]
    times = [float(f["timestamp"]) for f in feats] + [len(x) / SR]
    prob, labels, _ = chord_posteriors(x, ticks, tuning_hz)
    index = {lab: i for i, lab in enumerate(labels)}
    out = []
    for f, a, b in zip(feats, times, times[1:]):
        if f["label"] == "N" or b <= a:
            continue
        root, quality, bass, pc, triad = parse_chord(f["label"])
        cols = np.flatnonzero((ticks[:-1] < b) & (ticks[1:] > a))  # beats the chord overlaps
        if not len(cols):
            cols = np.array([int(np.clip(np.searchsorted(ticks, (a + b) / 2) - 1, 0, prob.shape[1] - 1))])
        mean_p = prob[:, cols].mean(axis=1)
        own = index[(pc, triad)]
        alt = int(np.argmax(np.where(np.arange(len(labels)) == own, -1, mean_p)))
        out.append({"chord_id": f"ch_{len(out) + 1:03d}", "symbol": f["label"], "root": root, "quality": quality,
                    "bass": bass, "start_sec": a, "end_sec": b, "confidence": float(mean_p[own]), "source": "chordino_nnls",
                    "alternatives": [{"symbol": triad_symbol(*labels[alt]), "confidence": float(mean_p[alt]),
                                      "source": "f0craft_chroma_templates"}]})
    return out


def find_chords(x: np.ndarray, ticks: np.ndarray, tuning_hz: float) -> list[dict]:
    if len(ticks) < 2:
        return []
    if chordino_available():
        return chordino_chords(x, ticks, tuning_hz)
    print("chords: the nnls-chroma Vamp plugin isn't installed, using chroma templates", file=sys.stderr)
    return chords(x, ticks, tuning_hz)


def chords(x: np.ndarray, ticks: np.ndarray, tuning_hz: float) -> list[dict]:
    """Template matching over beat-synchronous chroma with a bass-root bonus, smoothed by
    Viterbi. Each span keeps the runner-up chord as an alternative."""
    import librosa

    if len(ticks) < 2:
        return []
    prob, labels, energy = chord_posteriors(x, ticks, tuning_hz)
    path = librosa.sequence.viterbi(prob, librosa.sequence.transition_loop(len(labels), CHORD_STAY))
    voiced = energy > 0.05 * np.median(energy)  # no chord over silent beats

    spans = []
    for i, state in enumerate(path):
        if not voiced[i]:
            continue
        if spans and spans[-1]["state"] == state and spans[-1]["last"] == i - 1:
            spans[-1]["last"] = i
        else:
            spans.append({"state": int(state), "first": i, "last": i})
    out = []
    for n, sp in enumerate(spans):
        cols = slice(sp["first"], sp["last"] + 1)
        mean_p = prob[:, cols].mean(axis=1)
        root, quality = labels[sp["state"]]
        alt = int(np.argsort(mean_p)[-2] if np.argmax(mean_p) == sp["state"] else np.argmax(mean_p))
        ar, aq = labels[alt]
        sym = triad_symbol
        out.append({"chord_id": f"ch_{n + 1:03d}", "symbol": sym(root, quality), "root": NOTE_NAMES[root],
                    "quality": quality, "bass": None, "start_sec": float(ticks[sp["first"]]),
                    "end_sec": float(ticks[sp["last"] + 1]), "confidence": float(mean_p[sp["state"]]),
                    "source": "f0craft_chroma_viterbi",
                    "alternatives": [{"symbol": sym(ar, aq), "confidence": float(mean_p[alt]),
                                      "source": "f0craft_chroma_viterbi"}]})
    return out


def metrical_level(x: np.ndarray, tempo: dict, ticks: np.ndarray, tuning_hz: float) -> tuple[dict, np.ndarray]:
    """Harmonic-rhythm check on the beat tracker's metrical level, read from the beat-synchronous
    template chords (Chordino's segments don't follow the beat grid closely enough to count in
    beats). If changes sit more than ~4.5 beats apart, the tracker has most likely counted
    subdivisions (e.g. arpeggiated eighths), so re-track at the tempo that puts a change every
    4 beats. The tracker's own reading is kept as an alternative."""
    import librosa

    chord_list = chords(x, ticks, tuning_hz)
    if len(chord_list) < 4:
        return tempo, ticks
    # Sparse changes only say something about the beat level if the chords themselves are trusted:
    # on a dense mix the Viterbi path can sit on one weak chord for minutes.
    span = np.array([c["end_sec"] - c["start_sec"] for c in chord_list])
    if np.dot(span, [c["confidence"] for c in chord_list]) / span.sum() < CHORD_TRUST:
        return tempo, ticks
    starts = [int(np.argmin(np.abs(ticks - c["start_sec"]))) for c in chord_list]
    k = float(np.median(np.diff(starts)))
    if k <= 4.5:
        return tempo, ticks
    # ponytail: assumes one change per bar of 4; a song that truly changes chord every 2 bars is
    # halved. The original reading stays in alternatives; a downbeat tracker would settle it.
    bpm = tempo["bpm"] * 4 / k
    _, new_ticks = librosa.beat.beat_track(y=x, sr=SR, bpm=bpm, units="time")
    if len(new_ticks) < 8:
        return tempo, ticks
    bpm = float(60 / np.median(np.diff(new_ticks)))
    conf = tempo["confidence"] / 2  # a heuristic correction, not a measurement
    tempo = {"bpm": bpm, "confidence": round(conf, 3), "source": "f0craft_harmonic_rhythm_level",
             "alternatives": [{"bpm": tempo["bpm"], "confidence": tempo["confidence"], "source": tempo["source"]},
                              *tempo["alternatives"]]}
    return tempo, new_ticks


def _notes_from_worker(events: list[dict], source: str) -> list[dict]:
    """The worker's notes as UMDS notes. Basic Pitch's carry pitch bends in 1/3-semitone bins;
    pYIN's carry the pitch curve itself ("cents" every "hop" seconds) and a loudness velocity."""
    notes = []
    for n, ev in enumerate(sorted(events, key=lambda e: (e["start"], e["pitch"]))):
        if "cents" in ev:
            cents, hop = ev["cents"], ev["hop"]
        else:
            cents = [(b - BP_BEND_OFFSET_BINS) * 100 / 3 for b in ev["bends"]]
            hop = (ev["end"] - ev["start"]) / max(len(cents) - 1, 1)
        offset = float(np.clip(np.median(cents), -50, 50)) if cents else 0.0
        contour = None
        if cents and max(cents) - min(cents) > 0:  # keep the curve only when the pitch moves
            contour = [{"t_offset_sec": i * hop, "cents": c,
                        "freq_hz": 440.0 * 2 ** ((ev["pitch"] + c / 100 - 69) / 12)} for i, c in enumerate(cents)]
        amp = float(np.clip(ev["amplitude"], 0, 1))
        notes.append({"note_id": f"n_{n + 1:05d}", "pitch_midi": ev["pitch"], "cents_offset": offset,
                      "start_sec": ev["start"], "duration_sec": ev["end"] - ev["start"],
                      "velocity": ev.get("velocity") or int(np.clip(round(127 * amp), 1, 127)), "confidence": amp,
                      "source": source, "pitch_contour": contour})
    return notes


def stem_note_tracks(path: Path, stem_dir: Path | None = None,
                     report: Callable[[str, float], None] = lambda stage, f: None) -> list[dict]:
    """Demucs (htdemucs) stem separation, then Basic Pitch on each pitched, non-silent stem,
    both run in the Python 3.11 model environment. One UMDS track per stem; none if that
    environment isn't installed. With stem_dir, the stems' audio is left there as STEM.wav.
    The worker's progress lines are passed to report(stage, fraction of that stage)."""
    if not ML_PYTHON.exists():
        print(f"stems: {ML_PYTHON} not found, skipping stem separation and note transcription", file=sys.stderr)
        return []
    worker = Path(__file__).with_name("transcription_worker.py")
    with tempfile.TemporaryFile("w+") as out:  # a file, not a pipe: stderr is read while it runs
        run = subprocess.Popen([str(ML_PYTHON), str(worker), str(path), *([str(stem_dir)] if stem_dir else [])],
                               stdout=out, stderr=subprocess.PIPE, text=True)
        log = []
        try:
            for line in run.stderr:
                if line.startswith("@progress "):
                    _, stage, f = line.split()
                    report(stage, float(f))  # may raise: the import was cancelled
                else:
                    log.append(line)
        except BaseException:
            run.kill()
            run.wait()
            raise
        if run.wait():
            raise RuntimeError(f"{worker.name} failed on {path}:\n{''.join(log)[-3000:]}")
        out.seek(0)
        result = json.load(out)
    short = {"basic_pitch_icassp_2022": "basic_pitch", "librosa_pyin": "pyin"}
    return [{"track_id": f"demucs_{stem}_{short[r['algorithm']]}", "role": "melody", "instrument": stem,
             "provenance": "algorithmic", "algorithm": f"htdemucs+{short[r['algorithm']]}",
             "notes": _notes_from_worker(r["notes"], r["algorithm"])}
            for stem, r in result.items() if r["notes"] is not None]


def harmonic_stems(stem_dir: Path) -> np.ndarray | None:
    """Bass + other as mono, the parts that carry the harmony: no drums to flatten the chroma,
    no vocal melody to add passing notes. None without stems."""
    import soundfile as sf

    parts = [stem_dir / f"{n}.wav" for n in ("bass", "other")]
    if not all(p.exists() for p in parts):
        return None
    audio = [sf.read(p, dtype="float32") for p in parts]
    assert all(sr == SR for _, sr in audio), "stems must be at the pipeline's rate"
    return sum(a.mean(axis=1) for a, _ in audio)


def meter_downbeats(ticks: np.ndarray, chord_list: list[dict], beat_source: str) -> tuple[dict | None, list[dict], float]:
    """Meter and bar phase from where chord changes land: changes cluster on downbeats.
    Returns (time_signature, beats, confidence)."""
    if len(ticks) < 8 or len(chord_list) < 3:
        return None, [], 0.0
    change_beats = [int(np.argmin(np.abs(ticks - c["start_sec"]))) for c in chord_list[1:]]
    best = (0.0, 4, 0)
    for meter in (4, 3):  # 4 first: wins ties
        for phase in range(meter):
            score = float(np.mean([(b - phase) % meter == 0 for b in change_beats]))
            if score > best[0]:
                best = (score, meter, phase)
    score, meter, phase = best
    beats = [{"time_sec": float(t), "beat_number": (i - phase) % meter + 1, "is_downbeat": (i - phase) % meter == 0,
              "confidence": score, "source": beat_source} for i, t in enumerate(ticks)]
    ts = {"numerator": meter, "denominator": 4, "confidence": score, "source": "f0craft_chord_change_meter"}
    return ts, beats, score


def sections(x: np.ndarray, ticks: np.ndarray, duration: float) -> list[dict]:
    """Boundaries at peaks of a checkerboard novelty curve over beat-synchronous chroma+MFCC."""
    import librosa

    if len(ticks) < 16:
        return [{"section_id": "sec_01", "label": "section_1", "start_sec": 0.0, "end_sec": duration,
                 "confidence": 0.0, "source": "f0craft_novelty_sections"}]
    hop = 512
    frames = librosa.time_to_frames(ticks, sr=SR, hop_length=hop)
    feat = np.vstack([librosa.feature.chroma_cqt(y=x, sr=SR, hop_length=hop),
                      librosa.util.normalize(librosa.feature.mfcc(y=x, sr=SR, hop_length=hop, n_mfcc=13), axis=1)])
    sync = librosa.util.sync(feat, frames, aggregate=np.median)
    sync = sync / (np.linalg.norm(sync, axis=0, keepdims=True) + 1e-9)
    ssm = sync.T @ sync
    k = max(4, round(SECTION_KERNEL_SEC / float(np.median(np.diff(ticks)))))  # beats per kernel half
    kern = np.kron(np.array([[1, -1], [-1, 1]]), np.ones((k, k)))
    pad = np.pad(ssm, k, mode="edge")
    nov = np.array([np.sum(pad[i:i + 2 * k, i:i + 2 * k] * kern) for i in range(ssm.shape[0])])
    nov = np.clip(nov, 0, None)
    nov[:k] = nov[-k:] = 0  # the edge padding reads as a huge change and would drown every real one
    nov = nov / nov.max() if nov.max() > 0 else nov
    peaks = librosa.util.peak_pick(nov, pre_max=k, post_max=k, pre_avg=k, post_avg=k, delta=0.1, wait=2 * k)
    bounds = [0.0] + [float(ticks[min(p, len(ticks) - 1)]) for p in peaks if p > 0] + [duration]
    conf = [1.0] + [float(nov[p]) for p in peaks if p > 0]
    return [{"section_id": f"sec_{i + 1:02d}", "label": f"section_{i + 1}", "start_sec": a, "end_sec": b,
             "confidence": c, "source": "f0craft_novelty_sections"}
            for i, (a, b, c) in enumerate(zip(bounds[:-1], bounds[1:], conf))]


# Where each stage starts in an import's overall progress, 0..1: separation and the vocals' pitch
# tracking take most of it.
STAGES = {"reading": 0.0, "tempo": 0.04, "separating": 0.08, "splitting": 0.35, "transcribing_bass": 0.45,
          "transcribing_guitar": 0.5, "transcribing_piano": 0.55, "transcribing_other": 0.58,
          "transcribing_vocals": 0.62, "chords": 0.9, "done": 1.0}


def analyze(path: Path, report: Callable[[str, float], None] = lambda stage, f: None) -> UMDSDocument:
    """The song's UMDS document. report(stage, overall fraction 0..1) is called as it goes."""
    names = list(STAGES)

    def at(stage: str, f: float = 0.0) -> None:
        a = STAGES[stage]
        b = STAGES[names[names.index(stage) + 1]] if stage != "done" else 1.0
        report(stage, round(a + (b - a) * f, 3))

    at("reading")
    x, info = decode(path)
    duration = len(x) / SR
    lufs, offset, tuning_hz = loudness_offset_tuning(x)
    at("tempo")
    tempo, ticks = tempo_beats(x)
    with tempfile.TemporaryDirectory() as stem_dir:
        stem_tracks = stem_note_tracks(path, Path(stem_dir), lambda stage, f: at(stage, f) if stage in STAGES else None)
        harmonic = harmonic_stems(Path(stem_dir))
    at("chords")
    h = x if harmonic is None else harmonic[:len(x)]
    tempo, ticks = metrical_level(h, tempo, ticks, tuning_hz)
    chord_list = find_chords(h, ticks, tuning_hz)
    chord_source = (chord_list[0]["source"] if chord_list else "f0craft_chroma_viterbi") + ("" if harmonic is None else "_stems")
    beat_source = ("librosa_beat_track" if tempo["source"] == "f0craft_harmonic_rhythm_level"
                   else "essentia_rhythm_extractor_2013")
    ts, beats, _ = meter_downbeats(ticks, chord_list, beat_source)
    doc = {
        "schema_version": SCHEMA_VERSION, "generator": "f0craft-core", "song_id": str(uuid.uuid4()),
        "metadata": {"title": info["title"], "artist": info["artist"], "duration_sec": duration,
                     "source_type": "audio_file", "source_uri": str(path.resolve()), "sample_rate": info["sample_rate"],
                     "audio_offset_sec": offset, "tuning_a4_hz": tuning_hz, "loudness_lufs": lufs},
        "global_analysis": {"tempo": tempo, "key": key(x), "time_signature": ts},
        "tracks": [{"track_id": "full_mix_analysis", "role": "chords", "instrument": "full_mix",
                    "provenance": "algorithmic", "algorithm": chord_source,
                    "sections": sections(x, ticks, duration), "beats": beats, "chords": chord_list, "notes": []}],
    }
    doc["tracks"] += stem_tracks
    at("done")
    return UMDSDocument.model_validate(doc, strict=False)  # JSON-shaped input; validation still applies


def main(argv=None) -> int:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("audio", type=Path)
    p.add_argument("-o", "--out", type=Path)
    a = p.parse_args(argv)
    doc = analyze(a.audio)
    out = a.out or a.audio.with_suffix(".f0c")
    out.write_text(doc.model_dump_json(indent=2))
    g = doc.global_analysis
    print(f"{out}: {g.tempo.bpm:.1f} BPM, key {g.key.root} {g.key.mode}, "
          f"{len(doc.tracks[0].chords)} chords, {len(doc.tracks[0].sections)} sections", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
