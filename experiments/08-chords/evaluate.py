"""Chord accuracy of a recording: is the label covering most of each played chord the right one?

"triad" compares root and major/minor/... with sevenths dropped, as a player would hear a right
chord; "exact" wants the full quality."""

from __future__ import annotations

import json
import subprocess
from collections import Counter
from pathlib import Path

from synth import TONES, split

ROOT = Path(__file__).resolve().parents[2]
ANALYZE = ROOT / "build/experiments/08-chords/chord_analyze"
TRIAD = {"7": "", "maj7": "", "m7": "m"}


def analyze(wav: Path) -> dict:
    return json.loads(subprocess.run([str(ANALYZE), str(wav)], check=True, capture_output=True, text=True).stdout)


def triad(symbol: str | None):
    if not symbol or symbol == "N":
        return None
    root, q = split(symbol)
    return root, TRIAD.get(q, q)


def same(a: str | None, b: str | None) -> bool:
    """One triad under two names counts: C aug is E aug, and D sus2 is A sus4."""
    ta, tb = triad(a), triad(b)
    notes = lambda t: {(t[0] + k) % 12 for k in TONES[t[1]]}  # noqa: E731
    return ta == tb or (ta is not None and tb is not None and notes(ta) == notes(tb))


def heard(chords: list[dict], a: float, b: float) -> tuple[str, float]:
    """The label sounding longest in a..b, and its share of it."""
    share: Counter = Counter()
    for c in chords:
        share[c["symbol"]] += max(0.0, min(b, c["end"]) - max(a, c["start"]))
    share["N"] += (b - a) - sum(share.values())
    s, d = share.most_common(1)[0]
    return s, d / (b - a)


def evaluate(wav: Path, truth: list[tuple[str, float, float]]) -> dict:
    r = analyze(wav)
    rows, delay = [], []
    for s, a, b in truth:
        got, share = heard(r["chords"], a, b)
        rows.append((s, got, share))
        # Live: how long after the chord began its label was right.
        t = next((t for t, label, _ in r["live"] if a <= t < b and same(label, s)), None)
        if t is not None:
            delay.append(t - a)
    edges = []
    for _, a, _ in truth[1:]:
        near = min((abs(c["start"] - a) for c in r["chords"]), default=9)
        edges.append(near)
    n = len(rows)
    delay.sort()
    return {"n": n, "triad": sum(same(s, g) for s, g, _ in rows) / n, "exact": sum(s == g for s, g, _ in rows) / n,
            "wrong": [(s, g) for s, g, _ in rows if not same(s, g)],
            "inexact": [(s, g) for s, g, _ in rows if same(s, g) and s != g],
            "live_ms": 1000 * delay[len(delay) // 2] if delay else None, "edge_ms": 1000 * sorted(edges)[len(edges) // 2] if edges else None}


def false_chords(wav: Path) -> float:
    """Share of the recording called a chord where there is none."""
    r = analyze(wav)
    return sum(c["end"] - c["start"] for c in r["chords"]) / r["live"][-1][0]


if __name__ == "__main__":
    import sys
    import tempfile

    from synth import dataset, not_chords

    for font in sys.argv[1:] or ["tune"]:
        with tempfile.TemporaryDirectory() as d:
            for name, wav, truth in dataset(font, Path(d)):
                r = evaluate(wav, truth)
                print(f"{font:9} {name:24} triad {r['triad']:.0%} exact {r['exact']:.0%} of {r['n']}; live {r['live_ms']:.0f} ms, "
                      f"change {r['edge_ms']:.0f} ms; wrong {r['wrong'][:14]}; inexact {r['inexact'][:8]}")
            for name, wav in not_chords(font, Path(d)):
                print(f"{font:9} {name:24} called a chord {false_chords(wav):.0%} of the time")
