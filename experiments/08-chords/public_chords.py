"""P8 on public recordings of real players (experiments/datasets.py): strummed guitar and piano.

    python experiments/08-chords/public_chords.py

A chord counts as right when the label sounding longest during it names the right triad.

Only chords that were really sounding can be asked for, so each is listed by how long all its
notes sounded together:
  guitar  GuitarSet's accompaniment takes. The chord is the one on the lead sheet; the players
          damp, thin out and embellish it, and the notes marked per string say when its whole
          triad was sounding.
  piano   Saarland Music Data. Wherever the keys held, by finger or pedal, make up exactly one of
          the recogniser's chords.
The gate counts chords sounding for at least half a second ("strummed and held").
"""

from __future__ import annotations

import json
import sys
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import mido

sys.path[:0] = [str(Path(__file__).resolve().parent), str(Path(__file__).resolve().parents[1])]
from datasets import ROOT as DATA, have  # noqa: E402
from evaluate import TRIAD, analyze, same  # noqa: E402
from synth import NAMES, TONES, split  # noqa: E402

HELD = 0.5  # s
QUALITY = {"maj": "", "min": "m", "7": "7", "hdim7": "dim"}  # all that GuitarSet's lead sheets use
CHORDS = {frozenset((r + k) % 12 for k in t): NAMES[r] + s for s, t in reversed(TONES.items()) for r in range(12)}


def named(chords: list[dict], a: float, b: float) -> str:
    """The chord heard longest in a..b; "N" if none was."""
    share: Counter = Counter()
    for c in chords:
        if (d := min(b, c["end"]) - max(a, c["start"])) > 0:
            share[c["symbol"]] += d
    return share.most_common(1)[0][0] if share else "N"


def together(notes: list[tuple[float, float, int]], pcs: set[int], a: float, b: float) -> float:
    """Seconds of a..b in which every one of the pitch classes sounds."""
    edges = sorted({a, b, *(t for s, e, _ in notes for t in (s, e) if a < t < b)})
    return sum(y - x for x, y in zip(edges, edges[1:]) if pcs <= {n % 12 for s, e, n in notes if s <= x and e >= y})


def guitar_take(jams: Path) -> list[tuple[str, str, float]]:
    """(asked, heard, seconds its triad sounded) per chord."""
    marks = json.loads(jams.read_text())["annotations"]
    notes = [(n["time"], n["time"] + n["duration"], round(n["value"])) for m in marks if m["namespace"] == "note_midi" for n in m["data"]]
    heard = analyze(DATA / f"guitarset/audio/{jams.stem}_mic.wav")["chords"]
    out = []
    for c in next(m["data"] for m in marks if m["namespace"] == "chord"):
        root, q = c["value"].split(":")
        symbol, a, b = root + QUALITY[q], c["time"], c["time"] + c["duration"]
        r, q = split(symbol)
        out.append((symbol, named(heard, a + 0.15, b - 0.05), together(notes, {(r + k) % 12 for k in TONES[TRIAD.get(q, q)]}, a, b)))
    return out


def piano_take(mid: Path) -> list[tuple[str, str, float]]:
    t, keys, pedalled, down, symbol, since, spans = 0.0, set(), set(), False, None, 0.0, []
    for m in mido.MidiFile(mid):
        t += m.time
        if m.type == "note_on" and m.velocity:
            keys.add(m.note), pedalled.discard(m.note)
        elif m.type in ("note_on", "note_off"):
            keys.discard(m.note)
            if down:
                pedalled.add(m.note)
        elif m.type == "control_change" and m.control == 64:
            if not (down := m.value >= 64):
                pedalled.clear()
        now = CHORDS.get(frozenset(n % 12 for n in keys | pedalled))
        if now != symbol:
            if symbol and t - since >= 0.25:
                spans.append((symbol, since, t))
            symbol, since = now, t
    heard = analyze(mid.with_suffix(".wav"))["chords"]
    return [(s, named(heard, a + 0.05, b), b - a) for s, a, b in spans]


def score_all(least: tuple[float, ...] = (HELD,)) -> dict[str, dict[float, tuple[float, int]]]:
    """Per instrument: for each least sounding time, the share of chords right, and how many there were."""
    jobs = {"guitar": ("guitarset", guitar_take, "annotation/*_comp.jams"), "piano": ("smd-piano", piano_take, "*.mid")}
    res = {}
    with ThreadPoolExecutor() as pool:
        for inst, (name, take, files) in jobs.items():
            rows = [r for rs in pool.map(take, sorted((DATA / name).glob(files))) for r in rs]
            res[inst] = {}
            for d in least:
                ok = [same(s, g) for s, g, length in rows if length >= d]
                res[inst][d] = sum(ok) / len(ok), len(ok)
                print(f"{inst}: {res[inst][d][0]:.1%} of the {len(ok)} chords sounding at least {d} s")
    return res


if __name__ == "__main__":
    if not (have("guitarset") and have("smd-piano")):
        sys.exit("run experiments/datasets.py first")
    score_all((0.25, 0.5, 1.0, 1.5))
