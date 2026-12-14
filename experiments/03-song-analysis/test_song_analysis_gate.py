"""Phase 3 exit gate (spec §9, P3) on the rendered piano test set:

- BPM within ±2% on every (steady-tempo) song
- chord accuracy >= 80%: duration-weighted chord symbol recall, MIREX "majmin" vocabulary
- every output is a valid UMDS .f0c

    pytest experiments/03-song-analysis -s
    python experiments/03-song-analysis/test_song_analysis_gate.py [OUT_DIR]   # report, keeps files
"""

from __future__ import annotations

import json
import shutil
import sys
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

import numpy as np
import pytest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(ROOT))
import make_testset  # noqa: E402
from core.analysis import pipeline  # noqa: E402
from core.schema.umds import load  # noqa: E402

BPM_TOL, CHORD_MIN = 0.02, 0.80
PC = make_testset.PC


def majmin(symbol: str | None) -> tuple[int, str] | None:
    """(root pitch class, 'maj'|'min'), or None for no-chord. Accepts Harte (A:min7) and
    plain (Am, F#, Bbm) symbols; 7ths map to their triad."""
    if not symbol or symbol in ("N", "X"):
        return None
    if ":" in symbol:
        root, qual = symbol.split(":")
        return PC[root], "min" if qual.startswith("min") else "maj"
    root = symbol[:2] if len(symbol) > 1 and symbol[1] in "#b" else symbol[:1]
    return PC[root], "min" if symbol[len(root):].startswith("m") and not symbol[len(root):].startswith("maj") else "maj"


def chord_at(chords, t, start="start", end="end", sym="symbol"):
    for c in chords:
        if c[start] <= t < c[end]:
            return c[sym]
    return None


def chord_recall(truth: dict, est_chords: list) -> float:
    """Share of the annotated span (first chord to last) where the estimate's majmin label matches."""
    t0, t1 = truth["chords"][0]["start"], truth["chords"][-1]["end"]
    grid = np.arange(t0, t1, 0.01)
    hits = [majmin(chord_at(truth["chords"], t)) == majmin(chord_at(est_chords, t, "start_sec", "end_sec")) for t in grid]
    return float(np.mean(hits))


def midi_onsets(mid_path: Path) -> list[tuple[float, int]]:
    """(onset_sec, pitch) of every pitched note-on in a MIDI file. Channel 10 (index 9) is
    General MIDI percussion: its note numbers are drum sounds, not pitches."""
    import mido

    t, out = 0.0, []
    for msg in mido.MidiFile(mid_path):  # iteration yields delta times in seconds
        t += msg.time
        if msg.type == "note_on" and msg.velocity > 0 and msg.channel != 9:
            out.append((t, msg.note))
    return out


def note_f1(truth: list[tuple[float, int]], est: list[tuple[float, int]], tol: float = 0.05) -> float:
    """Onset-only note F1 (mir_eval's onset criterion): same MIDI pitch, onset within tol,
    each note matched at most once."""
    if not truth or not est:
        return 0.0
    used, hits = set(), 0
    for t, p in truth:
        cand = [(abs(e - t), i) for i, (e, q) in enumerate(est) if q == p and i not in used and abs(e - t) <= tol]
        if cand:
            used.add(min(cand)[1])
            hits += 1
    prec, rec = hits / len(est), hits / len(truth)
    return 2 * prec * rec / (prec + rec) if hits else 0.0


def evaluate(wav: Path, out_dir: Path) -> dict:
    truth = json.loads(wav.with_suffix(".truth.json").read_text())
    doc = pipeline.analyze(wav)
    f0c = out_dir / f"{truth['name']}.f0c"
    f0c.write_text(doc.model_dump_json(indent=2))
    doc = load(f0c)  # what was written must validate on its own
    g, tr = doc.global_analysis, doc.tracks[0]
    chords = [c.model_dump() for c in tr.chords]
    beats_true = np.array([b["time"] for b in truth["beats"]])
    beats_est = np.array([b.time_sec for b in tr.beats])
    hits = [np.min(np.abs(beats_est - b)) <= 0.07 for b in beats_true] if len(beats_est) else [False]
    tkey = truth["key"].split(":")
    return {
        "name": truth["name"], "bpm_true": truth["bpm"], "bpm_est": g.tempo.bpm,
        "bpm_error": g.tempo.bpm / truth["bpm"] - 1,
        "bpm_alternatives": [a.bpm for a in g.tempo.alternatives],
        "chord_recall": chord_recall(truth, chords),
        "span_sec": truth["chords"][-1]["end"] - truth["chords"][0]["start"],
        "key_true": truth["key"], "key_est": f"{g.key.root}:{g.key.mode[:3]}",
        "key_correct": PC[g.key.root] == PC[tkey[0]] and g.key.mode[:3] == tkey[1],
        "beat_recall_70ms": float(np.mean(hits)),
        "meter_true": truth["meter"], "meter_est": g.time_signature.numerator if g.time_signature else None,
        "audio_offset_sec": doc.metadata.audio_offset_sec, "lead_in_true": truth["lead_in_sec"],
        "sections": len(tr.sections),
        # Reported, not gated: the spec's P3 gate has no note criterion. None without Basic Pitch.
        # All stem tracks pooled: the truth MIDI isn't split by stem. None without the model env.
        "note_f1": note_f1(midi_onsets(wav.with_suffix(".mid")),
                           [(n.start_sec, n.pitch_midi) for t in doc.tracks[1:] for n in t.notes]) if len(doc.tracks) > 1 else None,
    }


def run(out_dir: Path) -> list[dict]:
    wavs = make_testset.build(out_dir)
    with ProcessPoolExecutor(max_workers=4) as pool:
        return list(pool.map(evaluate, wavs, [out_dir] * len(wavs)))


def chord_accuracy(results: list[dict]) -> float:
    """Duration-weighted over the whole test set."""
    return float(np.average([r["chord_recall"] for r in results], weights=[r["span_sec"] for r in results]))


def gate(results: list[dict]) -> list[str]:
    fails = [f"{r['name']}: BPM {r['bpm_est']:.1f} vs {r['bpm_true']} ({r['bpm_error']:+.1%})"
             for r in results if abs(r["bpm_error"]) > BPM_TOL]
    total = chord_accuracy(results)
    if total < CHORD_MIN:
        fails.append(f"chord accuracy {total:.1%} < {CHORD_MIN:.0%}")
    return fails


def print_report(results: list[dict]) -> None:
    print(f"{'song':<10} {'BPM true/est':>14} {'err':>7}  {'chords':>6}  {'key true/est':>16}  {'beats':>5}  meter  offset  notes F1")
    for r in results:
        print(f"{r['name']:<10} {r['bpm_true']:>5}/{r['bpm_est']:>7.2f} {r['bpm_error']:>+7.1%}  {r['chord_recall']:>6.1%}  "
              f"{r['key_true']:>7}/{r['key_est']:<8}{'✓' if r['key_correct'] else '✗'}  {r['beat_recall_70ms']:>5.0%}  "
              f"{r['meter_est']}/{r['meter_true']}    {r['audio_offset_sec']:.2f}s  "
              + (f"{r['note_f1']:>7.1%}" if r["note_f1"] is not None else "      -"))
    print(f"\nchord accuracy (duration-weighted): {chord_accuracy(results):.1%}")


@pytest.fixture(scope="module")
def results(tmp_path_factory):
    if not shutil.which("fluidsynth") or not make_testset.SOUNDFONT.exists():
        pytest.skip("needs fluidsynth and the FluidR3 soundfont (pacman -S fluidsynth soundfont-fluid)")
    return run(tmp_path_factory.mktemp("songs"))


def test_phase3_gate(results):
    print_report(results)
    assert not gate(results), gate(results)


def test_majmin_mapping():
    assert majmin("A:min7") == (9, "min") and majmin("G:7") == (7, "maj") and majmin("C:maj7") == (0, "maj")
    assert majmin("Bbm") == (10, "min") and majmin("F#") == (6, "maj") and majmin("Cmaj7") == (0, "maj")
    assert majmin("N") is None and majmin(None) is None


def test_note_f1():
    truth = [(1.0, 60), (2.0, 64), (3.0, 67)]
    assert note_f1(truth, truth) == 1.0
    assert note_f1(truth, [(1.03, 60), (2.0, 65), (3.2, 67)]) == 1 / 3  # one hit; wrong pitch; late
    assert note_f1(truth, [(1.0, 60), (1.01, 60)]) == 2 * (1 / 2 * 1 / 3) / (1 / 2 + 1 / 3)  # no double match


if __name__ == "__main__":
    res = run(Path(sys.argv[1] if len(sys.argv) > 1 else "out"))
    print_report(res)
    fails = gate(res)
    print("\nPASS" if not fails else "\nFAIL:\n  " + "\n  ".join(fails))
    sys.exit(1 if fails else 0)


def test_chordino_labels_parse():
    assert pipeline.parse_chord("C#m7") == ("C#", "min7", None, 1, "min")
    assert pipeline.parse_chord("E/B") == ("E", "maj", "B", 4, "maj")
    assert pipeline.parse_chord("Bbdim") == ("Bb", "dim", None, 10, "min")
    assert pipeline.parse_chord("Amaj7")[1:] == ("maj7", None, 9, "maj")
