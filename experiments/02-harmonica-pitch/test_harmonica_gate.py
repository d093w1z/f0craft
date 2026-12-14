"""Phase 2 exit gate on synthetic harmonica signals (spec §9, P2):

- steady notes within ±25 cents
- draw bends (-1, -2 semitones) classified within ±30 cents
- < 2% octave-jump errors

Generates the test phrase (synth.py), runs harmonica_analyze (C++/aubio) and
scores its frames against ground truth.

    pytest experiments/02-harmonica-pitch -s
    python experiments/02-harmonica-pitch/test_harmonica_gate.py [OUT_DIR]   # prints the report
"""

from __future__ import annotations

import json
import wave
import os
import subprocess
import sys
from collections import defaultdict
from pathlib import Path

import numpy as np
import pytest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(HERE))
import synth  # noqa: E402

BUILD = Path(os.environ.get("F0CRAFT_BUILD_DIR", ROOT / "build"))
EXE = BUILD / "experiments/02-harmonica-pitch/harmonica_analyze"

STEADY_CENTS, BEND_CENTS, OCTAVE_MAX = 25.0, 30.0, 0.02
FRAME_PASS = 0.95  # share of scored frames that must meet a cents gate


def analyze(wav: Path, out: Path) -> dict:
    subprocess.run([EXE, wav, "--key", "C", "--out", out], check=True, capture_output=True, text=True)
    return json.loads(out.read_text())


def score(truth: dict, est: dict) -> dict:
    sr, hop = truth["sample_rate"], truth["hop"]
    tf, ef = truth["frames"], est["frames"]
    t_truth = np.array(tf["t"])
    bounds = np.array(truth["boundaries_sec"])
    margin = est["frame"] / 2 / sr + 2 * hop / sr  # analysis window straddles the boundary

    rows = []
    for k, t in enumerate(ef["t"]):
        i = int(np.clip(np.searchsorted(t_truth, t), 0, len(t_truth) - 1))
        if i and abs(t_truth[i - 1] - t) < abs(t_truth[i] - t):
            i -= 1
        if np.min(np.abs(bounds - t)) < margin:
            continue
        true_m, est_m = tf["midi"][i], ef["midi"][k]
        rows.append({
            "t": t, "label": tf["label"][i], "true_midi": true_m,
            "pitched": ef["pitched"][k], "err_cents": None if true_m is None or est_m is None else (est_m - true_m) * 100,
            "true_pos": (tf["hole"][i], tf["breath"][i], tf["bend"][i]),
            "est_pos": (ef["hole"][k], ef["breath"][k], ef["bend"][k]),
            "state": ef["state"][k],
        })

    def frac(xs):
        return float(np.mean(xs)) if len(xs) else float("nan")

    report = {}
    voiced = [r for r in rows if r["true_midi"] is not None and r["label"] != "bend_glide"]
    pitched = [r for r in voiced if r["pitched"]]
    octave = [abs(r["err_cents"]) >= 600 for r in pitched]
    report["octave_errors"] = {"frames": len(pitched), "rate": frac(octave), "gate_max": OCTAVE_MAX}
    # Release tails are where real reeds fool YIN (even harmonics dominate); not a spec gate,
    # but the octave guard must keep it near zero.
    report["release_octave_errors"] = frac([abs(r["err_cents"]) >= 600 for r in pitched if r["label"] == "release"])
    silence = [r for r in rows if r["label"] == "silence"]
    report["silence_false_pitched"] = frac([r["pitched"] for r in silence])

    steady = [r for r in rows if r["label"] == "steady"]
    sp = [r for r in steady if r["pitched"]]
    report["steady"] = {
        "frames": len(steady),
        "voiced": frac([r["pitched"] for r in steady]),
        "within_25_cents": frac([abs(r["err_cents"]) <= STEADY_CENTS for r in sp]),
        "median_abs_cents": float(np.median([abs(r["err_cents"]) for r in sp])) if sp else None,
        "p95_abs_cents": float(np.percentile([abs(r["err_cents"]) for r in sp], 95)) if sp else None,
    }
    # Hole/breath accuracy where the pitch has a single reed (G4 = 2 draw = 3 blow is ambiguous by pitch alone).
    ambiguous = set(synth.BLOW) & set(synth.DRAW)
    natural = [r for r in sp if round(r["true_midi"]) not in ambiguous]
    report["steady"]["position_correct"] = frac([r["est_pos"] == r["true_pos"] for r in natural])

    by_depth = defaultdict(list)
    for r in rows:
        if r["label"] == "bend_hold":
            by_depth[r["true_pos"][2]].append(r)
    report["bend_hold"] = {}
    for depth, rs in sorted(by_depth.items(), reverse=True):
        ok = [r["pitched"] and r["est_pos"] == r["true_pos"] and abs(r["err_cents"]) <= BEND_CENTS for r in rs]
        report["bend_hold"][str(depth)] = {
            "frames": len(rs), "correct": frac(ok),
            "state_bend": frac([r["state"] in ("bend", "bend_hold") for r in rs]),
        }

    vib = [r for r in rows if r["label"] == "vibrato"]
    report["vibrato_state"] = frac([r["state"] == "vibrato" for r in vib])
    report["steady_state_stable"] = frac([r["state"] == "stable" for r in steady])
    return report


def gate(report: dict) -> list[str]:
    fails = []
    if report["octave_errors"]["rate"] >= OCTAVE_MAX:
        fails.append(f"octave errors {report['octave_errors']['rate']:.2%} >= 2%")
    s = report["steady"]
    if s["within_25_cents"] < FRAME_PASS or s["voiced"] < FRAME_PASS:
        fails.append(f"steady: {s['within_25_cents']:.1%} within ±25 c, {s['voiced']:.1%} voiced (need {FRAME_PASS:.0%})")
    for depth in ("-1", "-2"):
        correct = report["bend_hold"].get(depth, {}).get("correct", 0.0)
        if not correct >= FRAME_PASS:
            fails.append(f"bend {depth}: {correct:.1%} correct (need {FRAME_PASS:.0%})")
    return fails


@pytest.fixture(scope="module")
def report(tmp_path_factory):
    if not EXE.exists():
        pytest.skip(f"{EXE.name} not built (needs aubio: pacman -S aubio, then re-run cmake)")
    d = tmp_path_factory.mktemp("harp")
    wav, truth = synth.write(d)
    return score(json.loads(truth.read_text()), analyze(wav, d / "frames.json"))


def test_scorer_passes_a_perfect_estimate(tmp_path):
    truth = synth.render()[1]
    tf = truth["frames"]
    est = {"frame": 2048, "frames": {
        "t": tf["t"], "midi": tf["midi"], "pitched": [m is not None for m in tf["midi"]],
        "hole": tf["hole"], "breath": tf["breath"], "bend": tf["bend"],
        "state": ["bend_hold" if l == "bend_hold" else "vibrato" if l == "vibrato" else "stable" for l in tf["label"]],
    }}
    rep = score(truth, est)
    assert not gate(rep), gate(rep)
    assert rep["steady"]["position_correct"] == 1.0 and rep["octave_errors"]["rate"] == 0.0
    est["frames"]["midi"] = [m and m + 12 for m in tf["midi"]]  # every frame an octave high
    assert score(truth, est)["octave_errors"]["rate"] == 1.0


def test_phase2_gate(report):
    print(json.dumps(report, indent=2))
    assert not gate(report), gate(report)
    assert report["release_octave_errors"] < 0.01, "octave guard is not folding release tails"


if __name__ == "__main__":
    out = Path(sys.argv[1] if len(sys.argv) > 1 else "out")
    wav, truth = synth.write(out)
    rep = score(json.loads(truth.read_text()), analyze(wav, out / "frames.json"))
    print(json.dumps(rep, indent=2))
    fails = gate(rep)
    print("PASS" if not fails else "FAIL:\n  " + "\n  ".join(fails))
    sys.exit(1 if fails else 0)


# --- Real-recording scorer, exercised on synthetic takes in the same label format ---

import score_recordings  # noqa: E402

TAKES = {
    "naturals.wav": "1 -1 2 -2 3 -3 4 -4 5 -5 6 -6 7 -7 8 -8 9 -9 10 -10",
    "bends.wav": "-1' -2' -2'' -3' -3'' -3''' -4' -6'",
    "vibrato.wav": "-4~ 5~",
}


def labelled_set(d: Path, labels: dict, tuning_cents: float = 7.9) -> Path:
    """Synthesizes TAKES (harp tuned to A=442 by default) and writes labels.toml with `labels`."""
    for i, (f, tab) in enumerate(TAKES.items()):
        sig, _ = synth.render(seed=i + 1, events=synth.events_from_tab(tab), tuning_cents=tuning_cents, gap_sec=0.3)
        synth.write_wav(d / f, sig)
    toml = 'key = "C"\ntuning_a4_hz = "auto"\n' + "".join(f'\n[[take]]\nfile = "{f}"\ntab = "{t}"\n' for f, t in labels.items())
    (d / "labels.toml").write_text(toml)
    return d / "labels.toml"


@pytest.fixture
def exe():
    if not EXE.exists():
        pytest.skip(f"{EXE.name} not built (needs aubio)")
    return EXE


def test_recordings_scorer_passes_correct_labels(tmp_path, exe):
    rep = score_recordings.run(labelled_set(tmp_path, TAKES), exe)
    score_recordings.print_report(rep)
    assert abs(rep["tuning_offset_cents"] - 7.9) < 3  # A=442 found from the steady notes
    assert not score_recordings.gate(rep), score_recordings.gate(rep)
    assert set(rep["bends"]) == {"-1", "-2", "-3"} and rep["vibrato_share"] > 0.5


def test_recordings_scorer_catches_wrong_label(tmp_path, exe):
    wrong = dict(TAKES, **{"bends.wav": TAKES["bends.wav"].replace("-1'", "-2'", 1)})  # played 1 draw, labelled 2 draw
    fails = score_recordings.gate(score_recordings.run(labelled_set(tmp_path, wrong), exe))
    assert any(f.startswith("bend -1") for f in fails), fails


def test_recordings_scorer_reports_note_count_mismatch(tmp_path, exe):
    short = dict(TAKES, **{"naturals.wav": TAKES["naturals.wav"].rsplit(" ", 1)[0]})
    fails = score_recordings.gate(score_recordings.run(labelled_set(tmp_path, short), exe))
    assert any("naturals.wav: found 20 notes, tab has 19" in f for f in fails), fails


def test_recordings_scorer_reports_incomplete_bend(tmp_path, exe):
    events = [{"kind": "bend", "hole": 2, "breath": "draw", "bend": -1, "reach_cents": -40}]
    sig, _ = synth.render(seed=3, events=events, gap_sec=0.3)
    synth.write_wav(tmp_path / "attempt.wav", sig)
    (tmp_path / "labels.toml").write_text('key = "C"\ntuning_a4_hz = 440\n[[take]]\nfile = "attempt.wav"\ntab = "-2\'"\n')
    rep = score_recordings.run(tmp_path / "labels.toml", exe)
    (note,) = rep["notes"]
    assert "no held bend found" in note["error"]
    assert -55 < note["deepest_cents"] < -25 and note["target_cents"] == -100.0


def test_reference_follows_a_drifting_pitch():
    sr = 48000
    t = np.arange(int(1.5 * sr)) / sr
    midi = 67.0 - 0.45 * t / t[-1]  # a 2-draw-like sag: G4 down 45 cents
    phase = 2 * np.pi * np.cumsum(440 * 2 ** ((midi - 69) / 12)) / sr
    x = sum(a * np.sin(k * phase) for k, a in [(1, 0.5), (2, 1.0), (3, 0.4), (4, 0.2)])
    times = np.linspace(0.1, 1.4, 40)
    ref = score_recordings.reference_midi(x, sr, times, 67.0)
    truth = np.interp(times, t, midi)
    assert np.max(np.abs(ref - truth)) * 100 < 2.0


def test_recordings_scorer_catches_tracker_error(tmp_path, exe):
    labels = labelled_set(tmp_path, TAKES)
    cfg, takes = score_recordings.load_labels(labels)
    frames = [score_recordings.analyze(exe, tk["path"], tk["key"]) for tk in takes]
    for fr in frames:  # a tracker reading 40 cents sharp (still the right reed)
        fr["frames"]["midi"] = [m and m + 0.40 for m in fr["frames"]["midi"]]
    rep = score_recordings.score(cfg, takes, frames, [score_recordings.read_wav(tk["path"]) for tk in takes])
    assert rep["steady"]["correct"] < 0.05
    assert any(f.startswith("steady notes") for f in score_recordings.gate(rep))


def test_read_wav_24bit_stereo(tmp_path):
    vals = np.array([0, 1, -1, 2**23 - 1, -(2**23), 12345, -12345, 0])  # L/R pairs
    raw = b"".join(int(v).to_bytes(3, "little", signed=True) for v in vals)
    with wave.open(str(tmp_path / "s.wav"), "wb") as w:
        w.setnchannels(2), w.setsampwidth(3), w.setframerate(44100), w.writeframes(raw)
    x, sr = score_recordings.read_wav(tmp_path / "s.wav")
    assert sr == 44100 and np.allclose(x * 2**23, vals.reshape(-1, 2).mean(axis=1))


def test_real_recordings_regression(exe):
    """test-data/harmonica: real takes. Steady and octave criteria only until bends are recorded."""
    labels = ROOT / "test-data/harmonica/labels.toml"
    rep = score_recordings.run(labels, exe)
    assert not [f for f in rep["files"] if "error" in f], rep["files"]
    assert rep["steady"]["correct"] >= score_recordings.FRAME_PASS, rep["steady"]
    assert rep["octave_errors"]["rate"] < score_recordings.OCTAVE_MAX, rep["octave_errors"]
