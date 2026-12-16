"""P6 gate on real recordings, made with experiments/record.py guitar, voice or keyboard.

    python experiments/11-instrument-validation/pitch_recordings.py [folder]

Per instrument (spec §9, P6):
  steady notes   >= 95 % of frames within ±25 cents of the pitch in the recording. The gate judges
                 the tracker, not the player: that pitch is read separately, from the harmonic
                 peaks of an FFT (as in P2). How far the player was from the note is only reported.
  octave errors  < 2 % of pitched frames half an octave or more from the note asked for.
  a clean take   the tune, scored against itself as written in self-paced mode, >= 90.
                 Voice is judged on public recordings instead (public_tunes.py).
"""

from __future__ import annotations

import json
import subprocess
import sys
from collections import defaultdict
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT), str(ROOT / "experiments/02-harmonica-pitch")]
from core.schema.umds import Track  # noqa: E402
from core.scoring.scorer import score  # noqa: E402
from score_recordings import read_wav, reference_midi  # noqa: E402

FOLDER = ROOT / "test-data/instruments"
ANALYZE = ROOT / "build/experiments/11-instrument-validation/pitch_analyze"
STEADY_CENTS, MIN_STEADY, MAX_OCTAVE, MIN_SCORE = 25.0, 0.95, 0.02, 90.0
MIN_SUNG = 85.0  # voice: average over the public children's songs
EARLY, LATE, ATTACK, BEFORE_NEXT = 0.15, 0.6, 0.08, 0.25  # s: a note starts this near its cue; its attack and end are left out
MIN_HEARD, MAX_OFF = 0.15, 0.2  # s of a note that must be tracked; share of notes that may be something else


def analyze(wav: Path, kind: str) -> dict:
    return json.loads(subprocess.run([str(ANALYZE), str(wav), kind], check=True, capture_output=True, text=True).stdout)


def steady(wav: Path, take: dict, r: dict) -> dict:
    x, sr = read_wav(wav)
    t, midi = np.array(r["t"]), np.array([np.nan if m is None else m for m in r["midi"]])
    starts = [n["start_sec"] for n in r["take"]["notes"]]
    good, octave, other, player, worst = [], [], [], [], []
    for want, a, b in take["cues"]:
        start = next((n for n in starts if a - EARLY <= n <= a + LATE), a)  # a late player is still on the last note
        sel = np.flatnonzero((t >= start + ATTACK) & (t < b - BEFORE_NEXT))
        on = sel[~np.isnan(midi[sel])]
        if not len(on) or t[on[-1]] - t[on[0]] < MIN_HEARD:
            good += [False] * len(sel)  # a note the tracker didn't hear counts against it
            worst.append((want, "not heard"))
            continue
        octave += list(np.abs(midi[on] - want) >= 6)
        off = float(np.median(midi[on])) - want
        if 0.8 < abs(off) < 6:
            other.append((want, round(want + off, 1)))
            continue
        sel = np.arange(on[0], on[-1] + 1)
        sel = sel[np.array(r["loud"])[sel]]  # a plucked note fades below the level gate before its beats are over
        err = (midi[sel] - reference_midi(x, sr, t[sel], want)) * 100
        ok = np.abs(err) <= STEADY_CENTS  # unpitched frames are NaN: not ok
        good += list(ok)
        player.append(100 * off)
        if ok.mean() < MIN_STEADY:
            worst.append((want, f"{ok.mean():.0%}"))
    return {"steady": float(np.mean(good)) if good else 0.0, "octave": octave, "other": other, "notes": len(take["cues"]),
            "player_cents": float(np.median(np.abs(player))) if player else None, "worst": worst}


def reference(take: dict) -> Track:
    return Track.model_validate({"track_id": "tune", "role": "melody", "instrument": take["instrument"], "provenance": "human_verified", "notes": [
        {"note_id": f"n_{i:04}", "pitch_midi": n, "start_sec": a, "duration_sec": b - a, "cents_offset": 0.0, "confidence": 1.0, "source": "written"}
        for i, (n, a, b) in enumerate(take["cues"], 1)]}, strict=False)


def score_all(folder: Path) -> dict:
    """Per instrument: what it measured, and the reasons it fails, if any."""
    res: dict = defaultdict(lambda: {"fails": []})
    for label in sorted(folder.glob("*.json")):
        take = json.loads(label.read_text())
        r, out = analyze(label.with_suffix(".wav"), take["kind"]), res[take["instrument"]]
        if take["style"] == "steady":
            s = out["steady"] = steady(label.with_suffix(".wav"), take, r)
            rate = float(np.mean(s["octave"])) if s["octave"] else 0.0
            print(f"{label.stem:20} {s['steady']:.1%} of frames within ±25 cents, octave errors {rate:.1%}, "
                  f"player {s['player_cents'] or 0:.0f} cents off; weak notes {s['worst'] or 'none'}; other notes played {s['other'] or 'none'}")
            if s["steady"] < MIN_STEADY:
                out["fails"].append(f"steady notes {s['steady']:.1%} within ±25 cents")
            if rate >= MAX_OCTAVE:
                out["fails"].append(f"octave errors {rate:.1%} (or it was played in another octave)")
            if len(s["other"]) > MAX_OFF * s["notes"]:
                out["fails"].append("too many other notes played: record it again")
        else:
            s = out["tune"] = score(reference(take), Track.model_validate(r["take"], strict=False), mode="dtw_practice", instrument="audio")["summary"]
            print(f"{label.stem:20} score {s['composite_score']:.0f}: {s['matched']} of {s['reference_notes']} notes, {s['extra']} extra, "
                  f"timing {s['timing_score']:.0%}, intonation {s['intonation']['score']:.0%}")
            if s["composite_score"] < MIN_SCORE:
                out["fails"].append(f"the tune scored {s['composite_score']:.0f}")
    for out in res.values():
        out["fails"] += [f"no {k} take" for k in ("steady", "tune") if k not in out]
    return dict(res)


if __name__ == "__main__":
    res = score_all(Path(sys.argv[1]) if len(sys.argv) > 1 else FOLDER)
    if not res:
        sys.exit("no recordings yet: make them with experiments/record.py guitar, voice or keyboard")
    for inst, r in res.items():
        print(f"{inst}: {'FAIL: ' + '; '.join(r['fails']) if r['fails'] else 'PASS'}")
    print("not recorded:", ", ".join({"guitar", "voice", "keyboard"} - set(res)) or "none")
    sys.exit(any(r["fails"] for r in res.values()))
