"""Richter-tuned 10-hole diatonic harmonica: layout, tab notation, and the deterministic
verifier for generated tabs (spec §3.2, §3.5). Mirrors engine-rt/src/dsp/richter.cpp.

Tab notation: 4 = hole 4 blow, -4 = hole 4 draw, one apostrophe per semitone of bend
(-3'' = hole 3 draw, whole-step bend; 8' = hole 8 blow, half-step bend), ~ suffix = vibrato.
Only draw bends on holes 1-6 and blow bends on 7-10 exist, unless layout="overblow": then 4o = hole 4
overblow, -8o = hole 8 overdraw (a semitone above the higher reed; holes 1, 4, 5, 6, 7, 8, 9, 10).
layout="chromatic": 12 holes, + suffix = slide in (a semitone up): 4+  -4+.
"""

from __future__ import annotations

import re

BLOW = [60, 64, 67, 72, 76, 79, 84, 88, 91, 96]  # C harp, holes 1..10
DRAW = [62, 67, 71, 74, 77, 81, 83, 86, 89, 93]
KEY_OFFSET = {"G": -5, "Ab": -4, "G#": -4, "A": -3, "Bb": -2, "A#": -2, "B": -1, "C": 0, "Db": 1, "C#": 1,
              "D": 2, "Eb": 3, "D#": 3, "E": 4, "F": 5, "F#": 6, "Gb": 6}
CHROM_BLOW = [60, 64, 67, 72, 72, 76, 79, 84, 84, 88, 91, 96]  # C chromatic, slide out, holes 1..12
CHROM_DRAW = [62, 65, 69, 71, 74, 77, 81, 83, 86, 89, 93, 95]
NOTE_NAMES = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"]


def reed_midi(hole: int, breath: str, bend: int = 0, key: str = "C", layout: str = "richter") -> int:
    """bend: semitones down (negative); +1 for an overblow/overdraw or, on the chromatic, the slide."""
    if layout == "chromatic":
        return (CHROM_BLOW if breath == "blow" else CHROM_DRAW)[hole - 1] + bend + KEY_OFFSET[key]
    if bend > 0:  # the lower reed overblows to a semitone above the higher one
        return max(BLOW[hole - 1], DRAW[hole - 1]) + bend + KEY_OFFSET[key]
    return (BLOW if breath == "blow" else DRAW)[hole - 1] + bend + KEY_OFFSET[key]


def max_bend(hole: int, breath: str) -> int:
    """Depth the reed can bend down (0 if it is the lower reed of its hole)."""
    blow, draw = BLOW[hole - 1], DRAW[hole - 1]
    higher = "draw" if draw > blow else "blow"
    return abs(draw - blow) - 1 if breath == higher else 0


def max_up(hole: int, breath: str, layout: str = "richter") -> int:
    """1 where the layout has a note a semitone above the reed (overblow, overdraw, slide), else 0."""
    if layout == "chromatic":
        return 1
    if layout == "overblow" and hole not in (2, 3):
        return 1 if breath != ("draw" if DRAW[hole - 1] > BLOW[hole - 1] else "blow") else 0
    return 0


_TAB = re.compile(r"^(-?)(1[0-2]|[1-9])('*)([o+]?)(~?)$")


def parse_tab(token: str, layout: str = "richter") -> dict:
    m = _TAB.match(token)
    if not m:
        raise ValueError(f"bad tab token {token!r} (examples: 4  -4  -3''  8'  -4~  4o  -4+)")
    breath, hole, bend = ("draw" if m[1] else "blow"), int(m[2]), -len(m[3])
    if hole > (12 if layout == "chromatic" else 10):
        raise ValueError(f"{token!r}: no hole {hole} on this harmonica")
    if m[4]:
        if bend:
            raise ValueError(f"{token!r}: a bend and {m[4]!r} together")
        if (m[4] == "+") != (layout == "chromatic") or not max_up(hole, breath, layout):
            raise ValueError(f"{token!r}: hole {hole} {breath} has no {m[4]!r} note")
        bend = 1
    elif bend and layout == "chromatic":
        raise ValueError(f"{token!r}: the chromatic does not bend")
    elif layout != "chromatic" and -bend > max_bend(hole, breath):
        raise ValueError(f"{token!r}: hole {hole} {breath} cannot bend {-bend} semitone(s)")
    if bend and m[5]:
        raise ValueError(f"{token!r}: vibrato on a held bend is not supported")
    return {"token": token, "hole": hole, "breath": breath, "bend": bend, "vibrato": bool(m[5])}


def format_tab(hole: int, breath: str, bend: int = 0, layout: str = "richter") -> str:
    up = ("+" if layout == "chromatic" else "o") if bend > 0 else ""
    return f"{'-' if breath == 'draw' else ''}{hole}{chr(39) * -bend}{up}"


def positions(key: str = "C", layout: str = "richter") -> list[dict]:
    """Every playable (hole, breath, bend) and its pitch, low to high."""
    chrom = layout == "chromatic"
    out = [{"tab": format_tab(h, b, d, layout), "hole": h, "breath": b, "bend": d, "midi": reed_midi(h, b, d, key, layout)}
           for h in range(1, 13 if chrom else 11) for b in ("blow", "draw")
           for d in range(max_up(h, b, layout), -(0 if chrom else max_bend(h, b)) - 1, -1)]
    return sorted(out, key=lambda p: (p["midi"], p["bend"] != 0, p["hole"]))


def tabs_for(midi: int, key: str = "C", layout: str = "richter") -> list[str]:
    """All ways to play a pitch; unbent reeds first. Empty if the harp can't play it."""
    return [p["tab"] for p in positions(key, layout) if p["midi"] == midi]


def note_name(midi: int) -> str:
    return f"{NOTE_NAMES[midi % 12]}{midi // 12 - 1}"


def verify_tab(token: str, target_midi: int, key: str = "C", layout: str = "richter") -> str | None:
    """None if the tab produces target_midi on this harp in `key`; otherwise the reason."""
    try:
        t = parse_tab(token, layout)
    except ValueError as e:
        return str(e)
    got = reed_midi(t["hole"], t["breath"], t["bend"], key, layout)
    if got != target_midi:
        fix = tabs_for(target_midi, key, layout)
        return (f"{token} plays {note_name(got)}, not {note_name(target_midi)}"
                + (f" (use {' or '.join(fix)})" if fix else f" ({note_name(target_midi)} is not playable on a {key} harp)"))
    return None


def verify_track(notes: list[dict], key: str = "C", layout: str = "richter") -> list[str]:
    """Every UMDS note carrying harmonica instrument_meta must sound its pitch_midi."""
    errors = []
    for n in notes:
        m = n.get("instrument_meta") or {}
        if m.get("hole") is None:
            errors.append(f"{n['note_id']}: no hole/breath given")
            continue
        token = format_tab(m["hole"], m["breath"], int(m.get("bend_semitones") or 0), layout)
        if err := verify_tab(token, n["pitch_midi"], key, layout):
            errors.append(f"{n['note_id']}: {err}")
    return errors


if __name__ == "__main__":  # self-check
    assert reed_midi(3, "draw", -2) == 69 and format_tab(3, "draw", -2) == "-3''"
    assert tabs_for(67) == ["-2", "3"] and tabs_for(73) == ["-4'"] and tabs_for(75) == []  # D#5 needs an overblow
    assert verify_tab("-4", 74) is None and "plays" in verify_tab("4", 74) and "cannot bend" in verify_tab("-1''", 60)
    assert len(positions("C")) == 20 + (1 + 2 + 3 + 1 + 0 + 1) + (0 + 1 + 1 + 2)  # naturals, draw bends 1-6, blow bends 7-10
    assert tabs_for(75, "C", "overblow") == ["4o"] and verify_tab("-8o", 89, "C", "overblow") is None
    assert verify_tab("4o", 75) is not None and verify_tab("2o", 68, "C", "overblow") is not None
    assert tabs_for(63, "C", "chromatic") == ["-1+"] and verify_tab("4+", 73, "C", "chromatic") is None
    assert len(positions("C", "chromatic")) == 48 and len(positions("C", "overblow")) == 40
    print("ok")
