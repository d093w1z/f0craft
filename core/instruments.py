"""Instrument profiles: what can be played, how it's written down, and how to check it.

Each profile says how the instrument is heard (`input`: MIDI or a microphone), its range, and
its notation: harmonica tab (core.harmonica), guitar tab as string:fret, or plain note names.
Notation tokens are checked by code, never trusted: a harmonica tab or guitar position must
sound the pitch it is written for.

    get("guitar").tokens(64)      -> ["1:0", "2:5", "3:9", "4:14", "5:19"]
    get("harmonica", "C").verify("-3", 69) -> "-3 plays B4, not A4 (use -3'')"
"""

from __future__ import annotations

import re
from dataclasses import dataclass

from core import harmonica
from core.harmonica import note_name

KINDS = ("keyboard", "piano", "guitar", "harmonica", "voice", "melodic")
HARPS = ("richter", "overblow", "chromatic")  # harmonica layouts (core.harmonica)

# Standard tuning, string 1 (high E) to string 6 (low E).
GUITAR_STANDARD = (64, 59, 55, 50, 45, 40)
GUITAR_FRETS = 19
_GUITAR_TOKEN = re.compile(r"([1-6]):(\d{1,2})")


def guitar_positions(midi: int) -> list[str]:
    """Every string:fret that sounds `midi`, high string first."""
    return [f"{s}:{midi - o}" for s, o in enumerate(GUITAR_STANDARD, 1) if 0 <= midi - o <= GUITAR_FRETS]


def _verify_guitar(token: str, midi: int) -> str | None:
    m = _GUITAR_TOKEN.fullmatch(token.strip())
    if not m:
        return f"{token!r} is not a string:fret position like 3:2 (string 1 = high E)"
    string, fret = int(m[1]), int(m[2])
    if fret > GUITAR_FRETS:
        return f"{token} is above fret {GUITAR_FRETS}"
    sounds = GUITAR_STANDARD[string - 1] + fret
    if sounds != midi:
        hint = " or ".join(guitar_positions(midi)) or "nothing in standard tuning"
        return f"{token} plays {note_name(sounds)}, not {note_name(midi)} (use {hint})"
    return None


@dataclass(frozen=True)
class Instrument:
    kind: str
    key: str = "C"  # harmonica only
    harp: str = "richter"  # harmonica layout: richter | overblow | chromatic

    @property
    def input(self) -> str:
        return "midi" if self.kind == "keyboard" else "audio"

    @property
    def name(self) -> str:
        """UMDS instrument string."""
        harp = f"harmonica_{'chromatic' if self.harp == 'chromatic' else 'diatonic'}_{self.key}"
        return {"harmonica": harp, "guitar": "guitar_standard"}.get(self.kind, self.kind)

    @property
    def label(self) -> str:
        harp = {"richter": f"10-hole diatonic harmonica in {self.key}",
                "overblow": f"10-hole diatonic harmonica in {self.key}, with overblows",
                "chromatic": f"12-hole chromatic harmonica in {self.key}"}[self.harp]
        return {"keyboard": "piano or keyboard", "piano": "piano or keyboard", "guitar": "guitar in standard tuning",
                "harmonica": harp, "voice": "voice", "melodic": "single-note instrument"}[self.kind]

    @property
    def notation(self) -> str | None:
        return {"harmonica": "harmonica tab", "guitar": "guitar tab (string:fret)"}.get(self.kind)

    @property
    def range(self) -> tuple[int, int]:
        return {"keyboard": (21, 108), "piano": (36, 108), "guitar": (40, GUITAR_STANDARD[0] + GUITAR_FRETS),
                "harmonica": (harmonica.positions(self.key, self.harp)[0]["midi"], harmonica.positions(self.key, self.harp)[-1]["midi"]),
                "voice": (40, 84), "melodic": (36, 96)}[self.kind]

    def tokens(self, midi: int) -> list[str]:
        """Ways to write `midi` in this instrument's notation; [] when it has none."""
        if self.kind == "harmonica":
            return harmonica.tabs_for(midi, self.key, self.harp)
        if self.kind == "guitar":
            return guitar_positions(midi)
        return []

    def playable(self, midi: int) -> bool:
        lo, hi = self.range
        return lo <= midi <= hi and (self.notation is None or bool(self.tokens(midi)))

    def verify(self, token: str | None, midi: int) -> str | None:
        """None if `token` is a correct way to play `midi`, else what's wrong."""
        if not self.playable(midi):
            return f"{note_name(midi)} can't be played on a {self.label}"
        if self.kind == "harmonica":
            return harmonica.verify_tab((token or "").strip(), midi, self.key, self.harp)
        if self.kind == "guitar":
            return _verify_guitar(token or "", midi)
        return None

    def meta(self, token: str | None) -> dict:
        """UMDS instrument_meta for a verified token."""
        if self.kind == "harmonica":
            t = harmonica.parse_tab(token.strip(), self.harp)
            return {"instrument": self.name, "hole": t["hole"], "breath": t["breath"], "bend_semitones": t["bend"],
                    "articulation": "vibrato" if t["vibrato"] else None}
        if self.kind == "guitar":
            string, fret = token.strip().split(":")
            return {"instrument": self.name, "string": int(string), "fret": int(fret)}
        return {"instrument": self.name}

    def sounds(self, meta: dict) -> int | None:
        """The pitch a note's instrument_meta plays, for tab instruments; None if it can't say."""
        try:
            if self.kind == "harmonica":
                return harmonica.reed_midi(meta["hole"], meta["breath"], int(meta["bend_semitones"] or 0), self.key, self.harp)
            if self.kind == "guitar":
                return GUITAR_STANDARD[meta["string"] - 1] + meta["fret"]
        except (KeyError, TypeError, IndexError):
            return None
        return None

    def layout(self) -> str:
        """The instrument's layout for a prompt: every playable note and how to write it."""
        lo, hi = self.range
        if self.kind == "harmonica":
            head = (f"Instrument: {self.label}. Tab: 4 = hole 4 blow, -4 = hole 4 draw, each ' is one semitone of "
                    "bend (-3'' = hole 3 draw bent a whole step)."
                    + {"richter": "", "overblow": " o is an overblow or overdraw, a semitone above the hole's higher reed "
                                                  "(4o = hole 4 overblow, -8o = hole 8 overdraw).",
                       "chromatic": " No bends; + is the slide pushed in, a semitone up (-4+ = hole 4 draw, slide in)."}[self.harp])
        elif self.kind == "guitar":
            head = ("Instrument: guitar in standard tuning (E2 A2 D3 G3 B3 E4). Tab: string:fret, string 1 is the "
                    "high E, fret 0 is the open string (3:2 = G string, fret 2 = A3).")
        else:
            return f"Instrument: {self.label}, range {note_name(lo)} to {note_name(hi)}. Write notes by name."
        rows = [f"  {note_name(m)}: {' or '.join(self.tokens(m))}" for m in range(lo, hi + 1) if self.tokens(m)]
        return head + "\nEvery playable note (note: ways to play it):\n" + "\n".join(rows)


def get(kind: str, key: str = "C", harp: str = "richter") -> Instrument:
    if kind not in KINDS:
        raise ValueError(f"unknown instrument {kind!r}: one of {', '.join(KINDS)}")
    if kind == "harmonica" and key not in harmonica.KEY_OFFSET:
        raise ValueError(f"unknown harp key {key!r}")
    if harp not in HARPS:
        raise ValueError(f"unknown harmonica layout {harp!r}: one of {', '.join(HARPS)}")
    return Instrument(kind, key, harp)


if __name__ == "__main__":
    g = get("guitar")
    assert g.tokens(64) == ["1:0", "2:5", "3:9", "4:14", "5:19"] and g.tokens(39) == []
    assert g.verify("3:2", 57) is None and "plays A3, not B3" in g.verify("3:2", 59)
    assert g.sounds(g.meta("6:3")) == 43
    assert g.meta("6:3") == {"instrument": "guitar_standard", "string": 6, "fret": 3}
    h = get("harmonica", "C")
    assert h.sounds(h.meta("-3''")) == 69 and h.verify("-3''", 69) is None and "plays B4" in h.verify("-3", 69) and not h.playable(75)
    assert get("keyboard").verify(None, 60) is None and get("voice").verify(None, 100) is not None
    assert "  E4: 2" in h.layout() and "  E2: 6:0" in g.layout()
    print("ok")
