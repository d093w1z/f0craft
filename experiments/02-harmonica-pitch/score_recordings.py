"""Phase 2 gate on real harmonica recordings, labelled with harmonica tab.

    python experiments/02-harmonica-pitch/score_recordings.py test-data/harmonica/labels.toml [--json report.json]

labels.toml (paths relative to it):

    key = "C"                 # harmonica key; a take may override it
    tuning_a4_hz = "auto"     # or a number such as 442; "auto" estimates it from the steady notes

    [[take]]
    file = "naturals.wav"
    tab = "1 -1 2 -2 3 -3 4 -4 5 -5 6 -6 7 -7 8 -8 9 -9 10 -10"

    [[take]]
    file = "bends_2.wav"
    tab = "-2' -2' -2'' -2''"

Each tab token is one note, separated from the next by a breath (>= 0.15 s of silence works).
The scorer finds notes as pitched regions and pairs them with the tokens in order.

The gate judges the tracker, not the player or the harp. Real takes have no ground-truth
pitch, so each frame is checked against an independent reference: f0 from the harmonic peaks
of an 85 ms FFT around the frame. How far each note is from the reed's nominal pitch (player
intonation, reed tuning) is reported, not gated.

Scoring, per token:
  steady (4, -4)  frames 80 ms inside each end must resolve to the labelled reed and be
                  within ±25 cents of the reference.
  bend (-3'')     the longest stable stretch below the natural pitch is the held bend; its
                  frames must resolve to the labelled hole/breath/depth and be within ±30
                  cents of the reference.
  vibrato (-4~)   reported only (share of frames labelled vibrato).
  octave errors   any pitched frame >= 600 cents outside the note's expected pitch range.
"""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
import tempfile
import tomllib
import wave
from collections import defaultdict
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import synth  # noqa: E402  (Richter layout + tab parsing)

ROOT = HERE.parents[1]
STEADY_CENTS, BEND_CENTS, OCTAVE_MAX, FRAME_PASS = 25.0, 30.0, 0.02, 0.95
MERGE_GAP, MIN_NOTE, STEADY_TRIM, BEND_TRIM = 0.060, 0.150, 0.080, 0.030  # seconds
RUN_TOL, BEND_BELOW = 0.35, 0.5  # semitones: stable-run tolerance, how far below natural a hold must be
REF_WIN, REF_SEARCH, REF_HARMONICS = 0.085, 0.06, 6  # reference: window (s), ±search per harmonic, harmonics used


def read_wav(path: Path) -> tuple[np.ndarray, int]:
    """Mono float samples from 8/16/24/32-bit integer PCM WAV."""
    try:
        with wave.open(str(path)) as w:
            sr, ch, sw = w.getframerate(), w.getnchannels(), w.getsampwidth()
            raw = w.readframes(w.getnframes())
    except wave.Error as e:
        raise ValueError(f"{path}: {e} (export as 16- or 24-bit integer PCM WAV)") from e
    if sw == 3:
        b = np.frombuffer(raw, np.uint8).reshape(-1, 3).astype(np.int32)
        v = b[:, 0] | b[:, 1] << 8 | b[:, 2] << 16
        v = np.where(v & 0x800000, v - (1 << 24), v)
    else:
        v = np.frombuffer(raw, {1: np.uint8, 2: "<i2", 4: "<i4"}[sw]).astype(np.int64) - (128 if sw == 1 else 0)
    return v.reshape(-1, ch).mean(axis=1) / float(1 << (8 * sw - 1)), sr


def reference_midi(x: np.ndarray, sr: int, times: np.ndarray, nominal_midi: float) -> np.ndarray:
    """Independent f0 per time: amplitude-weighted harmonic peaks (H1..H6, parabolic
    interpolation) of a Hann-windowed FFT, each searched ±6% around k x the nominal pitch."""
    n = int(REF_WIN * sr)
    nfft = 1 << (int(np.ceil(np.log2(n))) + 2)
    df, f_nom = sr / nfft, 440.0 * 2 ** ((nominal_midi - 69) / 12)
    starts = np.round(times * sr).astype(int) - n // 2
    ok = (starts >= 0) & (starts + n <= len(x))
    out = np.full(len(times), np.nan)
    if not ok.any():
        return out
    seg = x[starts[ok][:, None] + np.arange(n)] * np.hanning(n)
    spec = np.abs(np.fft.rfft(seg, nfft, axis=1)) + 1e-12
    num = den = 0.0
    for k in range(1, REF_HARMONICS + 1):
        lo, hi = int(k * f_nom * (1 - REF_SEARCH) / df), int(k * f_nom * (1 + REF_SEARCH) / df) + 1
        if hi + 1 >= spec.shape[1]:
            break
        i = lo + np.argmax(spec[:, lo:hi], axis=1)
        a, b, c = (np.log(spec[np.arange(len(i)), i + d]) for d in (-1, 0, 1))
        peak = (i + 0.5 * (a - c) / (a - 2 * b + c)) * df / k
        w = spec[np.arange(len(i)), i]
        num, den = num + w * peak, den + w
    out[ok] = 69 + 12 * np.log2((num / den) / 440.0)
    return out


def analyze(exe: Path, wav: Path, key: str) -> dict:
    with tempfile.TemporaryDirectory() as d:
        out = Path(d) / "frames.json"
        subprocess.run([exe, wav, "--key", key, "--out", out], check=True, capture_output=True, text=True)
        return json.loads(out.read_text())


def regions(t: np.ndarray, pitched: np.ndarray) -> list[tuple[int, int]]:
    """Pitched runs (index ranges, end exclusive), bridging dropouts up to MERGE_GAP."""
    out = []
    for i in np.flatnonzero(pitched):
        if out and t[i] - t[out[-1][1] - 1] <= MERGE_GAP:
            out[-1][1] = i + 1
        else:
            out.append([i, i + 1])
    return [(a, b) for a, b in out if t[b - 1] - t[a] >= MIN_NOTE]


def longest_run(p: np.ndarray, ok: np.ndarray) -> tuple[int, int] | None:
    """Longest contiguous stretch where ok holds and every value stays within RUN_TOL of the stretch mean."""
    best, n = None, len(p)
    for i in range(n):
        if not ok[i]:
            continue
        s = 0.0
        for j in range(i, n):
            if not ok[j]:
                break
            s += p[j]
            m = s / (j - i + 1)
            if np.max(np.abs(p[i:j + 1] - m)) > RUN_TOL:
                break
            if best is None or j + 1 - i > best[1] - best[0]:
                best = (i, j + 1)
    return best


def same_reed_pitch(pos, want, key) -> bool:
    """Resolved position matches, or produces the same pitch (G4 = 2 draw = 3 blow can't be
    told apart by pitch; the resolver's choice there depends on context, not the signal)."""
    if pos == want:
        return True
    hole, breath, bend = pos
    return hole is not None and synth.reed_midi(hole, breath, bend, key) == synth.reed_midi(*want, key)


def load_labels(path: Path) -> tuple[dict, list[dict]]:
    cfg = tomllib.loads(path.read_text())
    takes = cfg.get("take") or []
    if not takes:
        raise ValueError(f"{path}: no [[take]] entries")
    for tk in takes:
        tk["path"] = (path.parent / tk["file"]).resolve()
        tk["key"] = tk.get("key", cfg.get("key", "C"))
        if tk["key"] not in synth.KEY_OFFSET:
            raise ValueError(f"{tk['file']}: unknown key {tk['key']!r}")
        tk["notes"] = [synth.parse_tab(x) for x in tk["tab"].split()]
        if not tk["path"].exists():
            raise FileNotFoundError(tk["path"])
    return cfg, takes


def score(cfg: dict, takes: list[dict], frames: list[dict], audio: list[tuple[np.ndarray, int]]) -> dict:
    # 1. Pair notes with pitched regions.
    files, notes = [], []
    for tk, est, (x, sr) in zip(takes, frames, audio):
        f = est["frames"]
        t = np.array(f["t"])
        pitched = np.array(f["pitched"])
        midi = np.array([np.nan if m is None else m for m in f["midi"]])
        regs = regions(t, pitched)
        entry = {"file": tk["file"], "key": tk["key"], "tab": tk["tab"], "notes_expected": len(tk["notes"]),
                 "notes_found": len(regs)}
        files.append(entry)
        if len(regs) != len(tk["notes"]):
            entry["error"] = (f"found {len(regs)} notes, tab has {len(tk['notes'])}; notes found at "
                              + ", ".join(f"{t[a]:.2f}-{t[b - 1]:.2f}s" for a, b in regs))
            continue
        for n, (a, b) in zip(tk["notes"], regs):
            notes.append({**n, "file": tk["file"], "key": tk["key"], "x": x, "sr": sr, "t": t[a:b], "midi": midi[a:b],
                          "pitched": pitched[a:b], "state": f["state"][a:b],
                          "pos": list(zip(f["hole"][a:b], f["breath"][a:b], f["bend"][a:b]))})

    # 2. Tuning offset (cents, relative to A=440).
    tuning = cfg.get("tuning_a4_hz", "auto")
    steady = [n for n in notes if not n["bend"] and not n["vibrato"]]
    trim = lambda n, s: (n["t"] >= n["t"][0] + s) & (n["t"] <= n["t"][-1] - s) & n["pitched"]
    if tuning == "auto":
        devs = np.concatenate([n["midi"][trim(n, STEADY_TRIM)] * 100 - synth.reed_midi(n["hole"], n["breath"], key=n["key"]) * 100
                               for n in steady]) if steady else np.array([])
        offset = float(np.median(devs)) if len(devs) else 0.0
    else:
        offset = 1200 * np.log2(float(tuning) / 440.0)
    report = {"tuning_offset_cents": offset, "tuning_a4_hz": 440 * 2 ** (offset / 1200), "files": files}
    if abs(offset) > 50:
        report["error"] = f"tuning offset {offset:.0f} cents: wrong key in labels.toml?"

    # 3. Score each note.
    rows, octave, by_depth, steady_ok, vib = [], [], defaultdict(list), [], []
    for n in notes:
        nat = synth.reed_midi(n["hole"], n["breath"], key=n["key"]) + offset / 100
        target = nat + n["bend"]
        want = (n["hole"], n["breath"], n["bend"])
        row = {"file": n["file"], "token": n["token"], "start_sec": float(n["t"][0]),
               "dur_sec": float(n["t"][-1] - n["t"][0])}
        # Octave errors: anything far outside [target, natural].
        m = n["midi"][n["pitched"]]
        dist = np.maximum(0, np.maximum(target - m, m - nat)) * 100
        octave += list(dist >= 600)
        row["octave_frames"] = int((dist >= 600).sum())

        if n["bend"]:
            # Practice feedback: deepest point reached, and time spent within 30 c of the target.
            depth = (n["midi"][n["pitched"]] - nat) * 100
            row["target_cents"] = n["bend"] * 100.0
            row["deepest_cents"] = float(depth.min()) if len(depth) else None
            row["near_target_sec"] = float(np.sum(np.abs(depth - n["bend"] * 100) <= BEND_CENTS)) * (n["t"][1] - n["t"][0]) if len(depth) > 1 else 0.0
            below = n["pitched"] & (n["midi"] <= nat - BEND_BELOW)
            run = longest_run(np.nan_to_num(n["midi"]), below)
            if run is None or n["t"][run[1] - 1] - n["t"][run[0]] < MIN_NOTE:
                row["held_bend"] = None
                by_depth[n["bend"]].append(row | {"correct": 0.0, "frames": 0})
                rows.append(row | {"error": "no held bend found (>= 150 ms, >= 50 cents below natural)"})
                continue
            a, b = run
            sel = np.arange(a, b)[(n["t"][a:b] >= n["t"][a] + BEND_TRIM) & (n["t"][a:b] <= n["t"][b - 1] - BEND_TRIM)]
            ref = reference_midi(n["x"], n["sr"], n["t"][sel], target)
            err = (n["midi"][sel] - ref) * 100  # tracker vs reference: gated
            cents = (n["midi"][sel] - target) * 100  # player vs target: reported
            ok = [same_reed_pitch(n["pos"][i], want, n["key"]) and abs(e) <= BEND_CENTS for i, e in zip(sel, err)]
            row |= {"held_sec": float(n["t"][b - 1] - n["t"][a]), "held_median_cents": float(np.median(cents)),
                    "tracker_error_cents": float(np.nanmedian(np.abs(err))) if len(sel) else None,
                    "frames": len(ok), "correct": float(np.mean(ok)) if ok else 0.0,
                    "resolved": max(set(n["pos"][i] for i in sel), key=[n["pos"][i] for i in sel].count)}
            by_depth[n["bend"]].append(row)
        else:
            sel = np.flatnonzero(trim(n, STEADY_TRIM))
            total = int(((n["t"] >= n["t"][0] + STEADY_TRIM) & (n["t"] <= n["t"][-1] - STEADY_TRIM)).sum())
            cents = (n["midi"][sel] - nat) * 100
            if n["vibrato"]:
                share = float(np.mean([n["state"][i] == "vibrato" for i in sel])) if len(sel) else 0.0
                row |= {"vibrato_share": share, "median_cents": float(np.median(cents)) if len(sel) else None}
                vib.append(share)
            else:
                ref = reference_midi(n["x"], n["sr"], n["t"][sel], nat)
                err = (n["midi"][sel] - ref) * 100  # tracker vs reference: gated
                ok = [same_reed_pitch(n["pos"][i], want, n["key"]) and abs(e) <= STEADY_CENTS for i, e in zip(sel, err)]
                ok += [False] * (total - len(sel))  # unpitched frames inside the note count against it
                steady_ok += ok
                row |= {"median_cents": float(np.median(cents)) if len(sel) else None, "frames": total,
                        "tracker_error_cents": float(np.nanmedian(np.abs(err))) if len(sel) else None,
                        "correct": float(np.mean(ok)) if ok else 0.0}
        rows.append(row)

    report["notes"] = rows
    report["steady"] = {"notes": len(steady), "frames": len(steady_ok),
                        "correct": float(np.mean(steady_ok)) if steady_ok else None}
    report["bends"] = {str(d): {"notes": len(rs), "frames": sum(r["frames"] for r in rs),
                                "correct": float(np.average([r["correct"] for r in rs],
                                                            weights=[max(r["frames"], 1) for r in rs]))}
                       for d, rs in sorted(by_depth.items(), reverse=True)}
    report["octave_errors"] = {"frames": len(octave), "rate": float(np.mean(octave)) if octave else 0.0}
    report["vibrato_share"] = float(np.mean(vib)) if vib else None
    return report


def gate(report: dict) -> list[str]:
    fails = [f"{f['file']}: {f['error']}" for f in report["files"] if "error" in f]
    if "error" in report:
        fails.append(report["error"])
    s = report["steady"]["correct"]
    if s is None or s < FRAME_PASS:
        fails.append("steady notes: " + ("none recorded" if s is None else f"{s:.1%} of frames on the right reed within ±25 c of the reference"))
    for d in ("-1", "-2"):
        b = report["bends"].get(d)
        if not b:
            fails.append(f"draw bend {d}: none recorded")
        elif b["correct"] < FRAME_PASS:
            fails.append(f"bend {d}: {b['correct']:.1%} of held frames on the right reed within ±30 c of the reference")
    if report["octave_errors"]["rate"] >= OCTAVE_MAX:
        fails.append(f"octave errors {report['octave_errors']['rate']:.2%}")
    return fails


def print_report(r: dict) -> None:
    print(f"tuning: A4 = {r['tuning_a4_hz']:.1f} Hz ({r['tuning_offset_cents']:+.1f} cents)")
    for f in r["files"]:
        print(f"{f['file']}: {f['notes_found']}/{f['notes_expected']} notes" + (f"  ERROR {f['error']}" if "error" in f else ""))
    print("\nresult = frames where the tracker is on the labelled reed and agrees with an independent")
    print("FFT reference (±25 c steady, ±30 c bends). intonation = your pitch vs the reed's nominal (not gated).")
    print(f"\n{'file':<24} {'tab':<6} {'start':>6} {'result':>8}  detail")
    for n in r["notes"]:
        if "error" in n:
            res, det = "FAIL", n["error"]
            if n.get("deepest_cents") is not None:
                det += f"; deepest {n['deepest_cents']:+.0f} c of {n['target_cents']:+.0f} c"
        elif "vibrato_share" in n:
            res, det = "-", f"vibrato {n['vibrato_share']:.0%} of frames, centre {n['median_cents']:+.0f} c"
        elif "held_sec" in n:
            res = f"{n['correct']:.0%}"
            det = (f"tracker ±{n['tracker_error_cents']:.1f} c; held {n['held_sec']:.2f}s at {n['held_median_cents']:+.0f} c "
                   f"from target, deepest {n['deepest_cents']:+.0f} c, resolved {n['resolved']}")
        else:
            res = f"{n['correct']:.0%}"
            det = (f"tracker ±{n['tracker_error_cents']:.1f} c; intonation {n['median_cents']:+.1f} c"
                   if n["median_cents"] is not None else "unpitched")
        if n.get("octave_frames"):
            det += f", {n['octave_frames']} octave-error frames"
        print(f"{n['file']:<24} {n['token']:<6} {n['start_sec']:>5.2f}s {res:>8}  {det}")
    s = r["steady"]
    print(f"\nsteady: {s['correct']:.1%} of {s['frames']} frames" if s["correct"] is not None else "\nsteady: none")
    for d, b in r["bends"].items():
        print(f"bend {d}: {b['correct']:.1%} of {b['frames']} held frames ({b['notes']} notes)")
    print(f"octave errors: {r['octave_errors']['rate']:.2%} of {r['octave_errors']['frames']} frames")
    if r["vibrato_share"] is not None:
        print(f"vibrato recognised: {r['vibrato_share']:.0%} of frames (not gated)")


def run(labels: Path, exe: Path) -> dict:
    cfg, takes = load_labels(labels)
    return score(cfg, takes, [analyze(exe, tk["path"], tk["key"]) for tk in takes], [read_wav(tk["path"]) for tk in takes])


def main(argv=None) -> int:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("labels", type=Path)
    p.add_argument("--build", type=Path, default=ROOT / "build")
    p.add_argument("--json", type=Path, help="also write the full report here")
    a = p.parse_args(argv)
    exe = a.build / "experiments/02-harmonica-pitch/harmonica_analyze"
    if not exe.exists():
        sys.exit(f"missing {exe}: build first (needs aubio)")
    report = run(a.labels, exe)
    print_report(report)
    if a.json:
        a.json.write_text(json.dumps(report, indent=2, default=str))
    fails = gate(report)
    print("\nPASS" if not fails else "\nFAIL:\n  " + "\n  ".join(fails))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
