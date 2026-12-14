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

Scoring, per token:
  steady (4, -4)  frames 80 ms inside each end must be within ±25 cents of the reed's
                  nominal pitch (after the tuning offset) and on the right hole/breath.
  bend (-3'')     the longest stable stretch below the natural pitch is the held bend;
                  its frames must resolve to the right hole/breath/depth within ±30 cents.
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


def score(cfg: dict, takes: list[dict], frames: list[dict]) -> dict:
    # 1. Pair notes with pitched regions.
    files, notes = [], []
    for tk, est in zip(takes, frames):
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
            notes.append({**n, "file": tk["file"], "key": tk["key"], "t": t[a:b], "midi": midi[a:b],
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
            cents = (n["midi"][sel] - target) * 100
            ok = [same_reed_pitch(n["pos"][i], want, n["key"]) and abs(c) <= BEND_CENTS for i, c in zip(sel, cents)]
            row |= {"held_sec": float(n["t"][b - 1] - n["t"][a]), "held_median_cents": float(np.median(cents)),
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
                ok = [same_reed_pitch(n["pos"][i], want, n["key"]) and abs(c) <= STEADY_CENTS for i, c in zip(sel, cents)]
                ok += [False] * (total - len(sel))  # unpitched frames inside the note count against it
                steady_ok += ok
                row |= {"median_cents": float(np.median(cents)) if len(sel) else None, "frames": total,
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
        fails.append("steady notes: " + ("none recorded" if s is None else f"{s:.1%} of frames within ±25 c on the right reed"))
    for d in ("-1", "-2"):
        b = report["bends"].get(d)
        if not b:
            fails.append(f"draw bend {d}: none recorded")
        elif b["correct"] < FRAME_PASS:
            fails.append(f"bend {d}: {b['correct']:.1%} of held frames correct within ±30 c")
    if report["octave_errors"]["rate"] >= OCTAVE_MAX:
        fails.append(f"octave errors {report['octave_errors']['rate']:.2%}")
    return fails


def print_report(r: dict) -> None:
    print(f"tuning: A4 = {r['tuning_a4_hz']:.1f} Hz ({r['tuning_offset_cents']:+.1f} cents)")
    for f in r["files"]:
        print(f"{f['file']}: {f['notes_found']}/{f['notes_expected']} notes" + (f"  ERROR {f['error']}" if "error" in f else ""))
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
            det = (f"held {n['held_sec']:.2f}s at {n['held_median_cents']:+.0f} c from target, "
                   f"deepest {n['deepest_cents']:+.0f} c, resolved {n['resolved']}")
        else:
            res, det = f"{n['correct']:.0%}", f"{n['median_cents']:+.1f} c" if n["median_cents"] is not None else "unpitched"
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
    return score(cfg, takes, [analyze(exe, tk["path"], tk["key"]) for tk in takes])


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
