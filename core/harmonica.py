"""Richter-tuned 10-hole diatonic harmonica: layout, tab notation, and the deterministic
verifier for generated tabs (spec §3.2, §3.5). Mirrors engine-rt/src/dsp/richter.cpp.

Tab notation: 4 = hole 4 blow, -4 = hole 4 draw, one apostrophe per semitone of bend
(-3'' = hole 3 draw, whole-step bend; 8' = hole 8 blow, half-step bend), ~ suffix = vibrato.
Only draw bends on holes 1-6 and blow bends on 7-10 exist; no overblows/overdraws.
"""

from __future__ import annotations

import re

BLOW = [60, 64, 67, 72, 76, 79, 84, 88, 91, 96]  # C harp, holes 1..10
DRAW = [62, 67, 71, 74, 77, 81, 83, 86, 89, 93]
KEY_OFFSET = {"G": -5, "Ab": -4, "G#": -4, "A": -3, "Bb": -2, "A#": -2, "B": -1, "C": 0, "Db": 1, "C#": 1,
              "D": 2, "Eb": 3, "D#": 3, "E": 4, "F": 5, "F#": 6, "Gb": 6}
NOTE_NAMES = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"]


def reed_midi(hole: int, breath: str, bend: int = 0, key: str = "C") -> int:
    return (BLOW if breath == "blow" else DRAW)[hole - 1] + bend + KEY_OFFSET[key]


def max_bend(hole: int, breath: str) -> int:
    """Depth the reed can bend down (0 if it is the lower reed of its hole)."""
    blow, draw = BLOW[hole - 1], DRAW[hole - 1]
    higher = "draw" if draw > blow else "blow"
    return abs(draw - blow) - 1 if breath == higher else 0


_TAB = re.compile(r"^(-?)(10|[1-9])('*)(~?)$")


def parse_tab(token: str) -> dict:
    m = _TAB.match(token)
    if not m:
        raise ValueError(f"bad tab token {token!r} (examples: 4  -4  -3''  8'  -4~)")
    breath, hole, bend = ("draw" if m[1] else "blow"), int(m[2]), -len(m[3])
    if -bend > max_bend(hole, breath):
        raise ValueError(f"{token!r}: hole {hole} {breath} cannot bend {-bend} semitone(s)")
    if bend and m[4]:
        raise ValueError(f"{token!r}: vibrato on a held bend is not supported")
    return {"token": token, "hole": hole, "breath": breath, "bend": bend, "vibrato": bool(m[4])}


def format_tab(hole: int, breath: str, bend: int = 0) -> str:
    return f"{'-' if breath == 'draw' else ''}{hole}{chr(39) * -bend}"


def positions(key: str = "C") -> list[dict]:
    """Every playable (hole, breath, bend) and its pitch, low to high."""
    out = [{"tab": format_tab(h, b, d), "hole": h, "breath": b, "bend": d, "midi": reed_midi(h, b, d, key)}
           for h in range(1, 11) for b in ("blow", "draw") for d in range(0, -max_bend(h, b) - 1, -1)]
    return sorted(out, key=lambda p: (p["midi"], p["bend"] != 0, p["hole"]))


def tabs_for(midi: int, key: str = "C") -> list[str]:
    """All ways to play a pitch; unbent reeds first. Empty if the harp can't play it."""
    return [p["tab"] for p in positions(key) if p["midi"] == midi]


def note_name(midi: int) -> str:
    return f"{NOTE_NAMES[midi % 12]}{midi // 12 - 1}"


def verify_tab(token: str, target_midi: int, key: str = "C") -> str | None:
    """None if the tab produces target_midi on a Richter harp in `key`; otherwise the reason."""
    try:
        t = parse_tab(token)
    except ValueError as e:
        return str(e)
    got = reed_midi(t["hole"], t["breath"], t["bend"], key)
    if got != target_midi:
        fix = tabs_for(target_midi, key)
        return (f"{token} plays {note_name(got)}, not {note_name(target_midi)}"
                + (f" (use {' or '.join(fix)})" if fix else f" ({note_name(target_midi)} is not playable on a {key} harp)"))
    return None


def verify_track(notes: list[dict], key: str = "C") -> list[str]:
    """Every UMDS note carrying harmonica instrument_meta must sound its pitch_midi."""
    errors = []
    for n in notes:
        m = n.get("instrument_meta") or {}
        if m.get("hole") is None:
            errors.append(f"{n['note_id']}: no hole/breath given")
            continue
        token = format_tab(m["hole"], m["breath"], int(m.get("bend_semitones") or 0))
        if err := verify_tab(token, n["pitch_midi"], key):
            errors.append(f"{n['note_id']}: {err}")
    return errors


if __name__ == "__main__":  # self-check
    assert reed_midi(3, "draw", -2) == 69 and format_tab(3, "draw", -2) == "-3''"
    assert tabs_for(67) == ["-2", "3"] and tabs_for(73) == ["-4'"] and tabs_for(75) == []  # D#5 needs an overblow
    assert verify_tab("-4", 74) is None and "plays" in verify_tab("4", 74) and "cannot bend" in verify_tab("-1''", 60)
    assert len(positions("C")) == 20 + (1 + 2 + 3 + 1 + 0 + 1) + (0 + 1 + 1 + 2)  # naturals, draw bends 1-6, blow bends 7-10
    print("ok")
