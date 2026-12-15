"""P8 gate on real recordings, made with experiments/record.py guitar-chords or piano-chords.

    python experiments/08-chords/chord_recordings.py [folder]

A chord counts when the label covering most of it names the right triad. The half second after
its cue and the quarter before the next are left out: they hold the player's change, not the
recogniser's. Accuracy is gated per instrument, strummed and held together.
"""

from __future__ import annotations

import json
import sys
from collections import defaultdict
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from evaluate import ROOT, evaluate  # noqa: E402

FOLDER = ROOT / "test-data/chords"
MIN_ACCURACY, AFTER_CUE, BEFORE_NEXT = 0.80, 0.5, 0.25


def score_all(folder: Path) -> dict:
    rows = defaultdict(list)
    for label in sorted(folder.glob("*.json")):
        take = json.loads(label.read_text())
        r = evaluate(label.with_suffix(".wav"), [(s, a + AFTER_CUE, b - BEFORE_NEXT) for s, a, b in take["cues"]])
        print(f"{label.stem:24} {r['triad']:.0%} of {r['n']} chords, {r['exact']:.0%} with the seventh right; "
              f"wrong (played, heard): {r['wrong'] or 'none'}")
        rows[take["instrument"]].append(r)
    return {inst: sum(r["triad"] * r["n"] for r in rs) / sum(r["n"] for r in rs) for inst, rs in rows.items()}


if __name__ == "__main__":
    res = score_all(Path(sys.argv[1]) if len(sys.argv) > 1 else FOLDER)
    if not res:
        sys.exit("no recordings yet: make them with experiments/record.py guitar-chords")
    for inst, acc in res.items():
        print(f"{inst}: {acc:.0%}, {'PASS' if acc >= MIN_ACCURACY else 'FAIL'} (at least 80%)")
    sys.exit(any(a < MIN_ACCURACY for a in res.values()))
