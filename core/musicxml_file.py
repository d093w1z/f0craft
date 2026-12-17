"""MusicXML score (.musicxml, .xml, .mxl) -> UMDS document: one track per pitched part, and a
"score" track with the beats, chord symbols and rehearsal marks. The score is laid out as it is
played: repeats, endings and D.C./D.S./coda/fine jumps are followed, and tempo changes move every
note after them. A score is authored data, not an estimate: provenance human_verified, confidence
1. What a score leaves out and we assume (no tempo, a key without its mode) has a lower one.

Not read: percussion, grace and cue notes, dynamics (velocity stays null: nobody played it),
ornaments and swing.
"""

from __future__ import annotations

import math
import re
import uuid
import xml.etree.ElementTree as ET
import zipfile
from dataclasses import dataclass, field
from fractions import Fraction
from pathlib import Path

from core.schema.umds import SCHEMA_VERSION, UMDSDocument

MAX_XML = 64 << 20     # bytes, unpacked
MAX_MEASURES = 20_000  # played, repeats included
MAX_MEASURE_QN = 256   # quarter notes in one measure
SOURCE = "musicxml"

STEPS = {"C": 0, "D": 2, "E": 4, "F": 5, "G": 7, "A": 9, "B": 11}
SHARPS = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"]
FLATS = ["C", "Db", "D", "Eb", "E", "F", "Gb", "G", "Ab", "A", "Bb", "B"]
UNITS = {"breve": 8, "whole": 4, "half": 2, "quarter": 1, "eighth": Fraction(1, 2), "16th": Fraction(1, 4),
         "32nd": Fraction(1, 8)}
# MusicXML chord kind -> (suffix of the symbol, UMDS quality), named as the analysis names them.
KINDS = {"major": ("", "maj"), "minor": ("m", "min"), "augmented": ("aug", "aug"), "diminished": ("dim", "dim"),
         "dominant": ("7", "7"), "major-seventh": ("maj7", "maj7"), "minor-seventh": ("m7", "min7"),
         "diminished-seventh": ("dim7", "dim7"), "augmented-seventh": ("aug7", "aug7"),
         "half-diminished": ("m7b5", "min7b5"), "major-minor": ("mmaj7", "minmaj7"),
         "major-sixth": ("6", "6"), "minor-sixth": ("m6", "min6"), "dominant-ninth": ("9", "9"),
         "major-ninth": ("maj9", "maj9"), "minor-ninth": ("m9", "min9"), "dominant-11th": ("11", "11"),
         "major-11th": ("maj11", "maj11"), "minor-11th": ("m11", "min11"), "dominant-13th": ("13", "13"),
         "major-13th": ("maj13", "maj13"), "minor-13th": ("m13", "min13"),
         "suspended-second": ("sus2", "sus2"), "suspended-fourth": ("sus4", "sus4"), "power": ("5", "5")}


def _degrees(harmony: ET.Element, suffix: str, quality: str) -> tuple[str, str]:
    """The chord's added, altered and left-out degrees, after its suffix and quality: Cadd9, C7b5, C(#11)."""
    detail = ""
    for d in harmony.findall("degree"):
        n, alter = _int(d.findtext("degree-value") or "", "a chord degree"), _int(d.findtext("degree-alter") or "0", "a chord degree")
        if not (1 <= n <= 13 and -2 <= alter <= 2):
            raise ValueError(f"not a readable score: chord degree {n} altered by {alter}")
        sign = "#" * alter if alter > 0 else "b" * -alter
        how = d.findtext("degree-type")
        if how == "add" and (n, alter) == (7, 0) and quality.startswith("sus"):
            suffix, quality = "7" + suffix, "7" + quality  # a seventh here is the minor one, as in a dominant chord
        elif how == "subtract":
            detail += f"no{n}"
        else:
            detail += sign + str(n) if sign else f"add{n}"
    # Bare after the root, the sign would read as the root's own: Cb5 is C flat with a fifth.
    return suffix + (f"({detail})" if detail[:1] in ("#", "b") and not suffix else detail), quality + detail


@dataclass
class Measure:
    """What all parts together say about one written measure. Offsets are in quarter notes."""
    length: Fraction = Fraction(0)
    meter: tuple[int, int] | None = None
    implicit: bool = False
    tempos: dict[Fraction, float] = field(default_factory=dict)
    chords: dict[Fraction, dict | None] = field(default_factory=dict)  # None: "no chord"
    mark: str | None = None  # rehearsal mark
    forward: bool = False
    backward: int = 0  # times the passage is played
    ending: frozenset[int] = frozenset()
    segno: bool = False
    coda: bool = False
    tocoda: bool = False
    dacapo: bool = False
    dalsegno: bool = False
    fine: bool = False


def _num(text: str | None, what: str) -> Fraction:
    try:
        v = float(text or "")
    except ValueError:
        v = math.nan
    if not math.isfinite(v) or abs(v) > 1e7:
        raise ValueError(f"not a readable score: {what} is {text!r}")
    return Fraction(v)


def _int(text: str | None, what: str) -> int:
    return int(_num(text, what))


def _root(path: Path) -> ET.Element:
    data = Path(path).read_bytes()
    if data[:2] == b"PK":  # .mxl: a zip whose container names the score
        try:
            with zipfile.ZipFile(path) as z:
                def read(name: str) -> bytes:
                    with z.open(name) as f:
                        out = f.read(MAX_XML + 1)
                    if len(out) > MAX_XML:
                        raise ValueError("the score is too large")
                    return out
                rootfile = ET.fromstring(read("META-INF/container.xml")).find(".//{*}rootfile")
                data = read(rootfile.get("full-path", "") if rootfile is not None else "")
        except (zipfile.BadZipFile, KeyError, RuntimeError, NotImplementedError, ET.ParseError) as e:
            raise ValueError(f"not a readable .mxl file: {e}") from e
    if len(data) > MAX_XML:
        raise ValueError("the score is too large")
    if b"<!ENTITY" in data:  # no score needs them; they can expand without bound
        raise ValueError("not a readable score: it declares XML entities")
    try:
        root = ET.fromstring(data)
    except ET.ParseError as e:
        raise ValueError(f"not readable as XML: {e}") from e
    if root.tag == "score-timewise":
        raise ValueError("this score is in the timewise layout: export it as score-partwise MusicXML")
    if root.tag != "score-partwise":
        raise ValueError(f"not a MusicXML score (it starts with <{root.tag}>)")
    return root


def _pitch_class(step: str | None, alter: str | None, transpose: int) -> str:
    if step not in STEPS:
        raise ValueError(f"not a readable score: note name {step!r}")
    a = _int(alter or "0", "alter")
    return (FLATS if a < 0 else SHARPS)[(STEPS[step] + a + transpose) % 12]


def _metronome_bpm(m: ET.Element) -> float | None:
    """Quarter notes a minute from a printed mark such as dotted quarter = 80."""
    rate, unit = re.search(r"\d+(\.\d+)?", m.findtext("per-minute") or ""), UNITS.get(m.findtext("beat-unit") or "")
    if not rate or not unit:
        return None
    return float(_num(rate[0], "tempo") * unit * (2 - Fraction(1, 2 ** min(len(m.findall("beat-unit-dot")), 4))))


def _read_part(part: ET.Element, measures: list[Measure], info: dict) -> list[list[dict]]:
    """The part's notes by written measure: {on, dur, pitch, stop, start} (tie flags); fills in
    what it says about the measures."""
    out: list[list[dict]] = []
    divisions, transpose, ending = Fraction(1), 0, frozenset()
    for i, el in enumerate(part.findall("measure")):
        if i == len(measures):
            measures.append(Measure())
        m, notes = measures[i], []
        m.implicit |= el.get("implicit") == "yes"
        at = onset = end = Fraction(0)

        def duration(x: ET.Element) -> Fraction:
            return max(Fraction(0), _num(x.findtext("duration"), "a duration") / divisions)

        def sound(s: ET.Element) -> None:
            if s.get("tempo") and (bpm := float(_num(s.get("tempo"), "tempo"))) > 0:
                m.tempos[at] = bpm
            m.dacapo |= s.get("dacapo") == "yes"
            m.fine |= s.get("fine") is not None
            m.dalsegno |= s.get("dalsegno") is not None
            m.tocoda |= s.get("tocoda") is not None
            m.segno |= s.get("segno") is not None
            m.coda |= s.get("coda") is not None

        for x in el:
            if x.tag == "attributes":
                if (d := x.findtext("divisions")) is not None:
                    divisions = _num(d, "divisions")
                    if divisions <= 0:
                        raise ValueError("not a readable score: divisions must be positive")
                if (t := x.find("transpose")) is not None:
                    transpose = (_int(t.findtext("chromatic") or "0", "transpose")
                                 + 12 * _int(t.findtext("octave-change") or "0", "transpose"))
                if (t := x.find("time")) is not None and t.find("beats") is not None:
                    num = sum(_int(b, "the meter") for b in (t.findtext("beats") or "").split("+"))  # 3+2 / 8
                    den = _int(t.findtext("beat-type"), "the meter")
                    if not 1 <= num <= 64 or den not in (1, 2, 4, 8, 16, 32):
                        raise ValueError(f"not a readable score: meter {num}/{den}")
                    m.meter = (num, den)
                if (k := x.find("key")) is not None and k.find("fifths") is not None and "key" not in info:
                    fifths, mode = _int(k.findtext("fifths"), "the key"), k.findtext("mode")
                    pc = fifths * 7 + (9 if mode == "minor" else 0) + transpose
                    info["key"] = {"root": (FLATS if fifths < 0 else SHARPS)[pc % 12],
                                   "mode": "minor" if mode == "minor" else "major",
                                   "confidence": 1.0 if mode in ("major", "minor") else 0.5, "source": SOURCE}
            elif x.tag == "note":
                if x.find("grace") is not None or x.find("cue") is not None:
                    continue
                dur = duration(x)
                if x.find("chord") is None:  # else it sounds with the note before it
                    onset, at = at, at + dur
                    end = max(end, at)  # here too: a bar can end in a rest
                if (p := x.find("pitch")) is None:
                    continue  # rest or percussion
                step = p.findtext("step")
                if step not in STEPS:
                    raise ValueError(f"not a readable score: note name {step!r}")
                midi = (12 * (_int(p.findtext("octave"), "an octave") + 1) + STEPS[step] + transpose
                        + round(_num(p.findtext("alter") or "0", "alter")))
                if not 0 <= midi <= 127:
                    raise ValueError(f"not a readable score: a note is out of range (MIDI {midi})")
                ties = {t.get("type") for t in x.findall("tie")}
                notes.append({"on": onset, "dur": dur, "pitch": midi, "stop": "stop" in ties, "start": "start" in ties})
            elif x.tag == "backup":
                at = max(Fraction(0), at - duration(x))
            elif x.tag == "forward":
                at += duration(x)
            elif x.tag == "direction":
                s = x.find("sound")
                if s is not None:
                    sound(s)
                if (s is None or not s.get("tempo")) and (mm := x.find("direction-type/metronome")) is not None \
                        and (bpm := _metronome_bpm(mm)):
                    m.tempos[at] = bpm
                m.segno |= x.find("direction-type/segno") is not None
                # A coda sign with "to coda" on it is where to leave, not where to land.
                m.coda |= x.find("direction-type/coda") is not None and (s is None or s.get("tocoda") is None)
                if mark := (x.findtext("direction-type/rehearsal") or "").strip():
                    m.mark = m.mark or mark
            elif x.tag == "sound":
                sound(x)
            elif x.tag == "harmony" and (kind := x.findtext("kind")):
                where = max(Fraction(0), at + _num(x.findtext("offset") or "0", "a chord's offset") / divisions)
                if kind == "none":
                    m.chords[where] = None
                elif x.find("root") is not None:
                    root = _pitch_class(x.findtext("root/root-step"), x.findtext("root/root-alter"), transpose)
                    bass = (_pitch_class(x.findtext("bass/bass-step"), x.findtext("bass/bass-alter"), transpose)
                            if x.find("bass") is not None else None)
                    suffix, quality = _degrees(x, *KINDS.get(kind, (x.find("kind").get("text") or f"({kind})", kind)))
                    m.chords[where] = {"symbol": root + suffix + (f"/{bass}" if bass else ""), "root": root,
                                       "quality": quality, "bass": bass}
            elif x.tag == "barline":
                if (r := x.find("repeat")) is not None:
                    if r.get("direction") == "forward":
                        m.forward = True
                    else:
                        m.backward = max(2, _int(r.get("times") or "2", "a repeat count"))
                if (e := x.find("ending")) is not None:
                    if e.get("type") == "start":
                        ending = frozenset(int(n) for n in re.findall(r"\d{1,3}", e.get("number") or ""))
                        m.ending = ending
                    else:
                        m.ending, ending = m.ending or ending, frozenset()
            end = max(end, at)
        m.ending = m.ending or ending
        if end > MAX_MEASURE_QN:
            raise ValueError(f"not a readable score: measure {i + 1} is {float(end):.0f} quarter notes long")
        m.length = max(m.length, end)
        out.append(notes)
    return out


def play_order(ms: list[Measure]) -> list[int]:
    """Written measures in the order they are played. After a D.C. or D.S. repeats aren't taken
    again and the last ending is played, as is usual."""
    last = [0] * len(ms)  # the highest ending number in the run of endings a measure belongs to
    for i in range(len(ms)):
        if ms[i].ending and not last[i]:
            j = i
            while j < len(ms) and ms[j].ending:
                j += 1
            last[i:j] = [max(max(m.ending) for m in ms[i:j])] * (j - i)
    segno = next((i for i, m in enumerate(ms) if m.segno), 0)
    coda = next((i for i in reversed(range(len(ms))) if ms[i].coda), None)
    order: list[int] = []
    i = start = 0
    turn, jumped = 1, False
    while i < len(ms):
        m = ms[i]
        if m.forward and i != start:
            start, turn = i, 1
        if m.ending and (last[i] if jumped else turn) not in m.ending:
            i += 1
            continue
        order.append(i)
        if len(order) > MAX_MEASURES:
            raise ValueError(f"the score is too long: over {MAX_MEASURES} measures with its repeats")
        if jumped and m.fine:
            break
        if jumped and m.tocoda and coda is not None and coda > i:
            i = start = coda
            turn = 1
            continue
        if m.backward and not jumped:
            if turn < max(m.backward, last[i]):
                turn += 1
                i = start
                continue
            start, turn = i + 1, 1
        elif m.ending and (i + 1 == len(ms) or not ms[i + 1].ending):
            start, turn = i + 1, 1  # out of the last ending: a later repeat starts after it
        if not jumped and (m.dacapo or m.dalsegno):
            jumped, i = True, segno if m.dalsegno else 0
            continue
        i += 1
    return order


def _part_names(root: ET.Element) -> dict[str, tuple[str, int, bool]]:
    """part id -> (track id, General MIDI program 0-127, is percussion)."""
    out: dict[str, tuple[str, int, bool]] = {}
    used = {"score"}
    for p in root.findall("part-list/score-part"):
        pid = p.get("id") or ""
        # Readable and safe in a URL; a capital first letter keeps clear of drill_... and user_take.
        name = re.sub(r"[^A-Za-z0-9]+", "_", p.findtext("part-name") or "").strip("_") or f"Part_{len(out) + 1}"
        name = base = name[0].upper() + name[1:]
        k = 2
        while name in used:
            name, k = f"{base}_{k}", k + 1
        used.add(name)
        program = _int(p.findtext("midi-instrument/midi-program") or "1", "a MIDI program") - 1
        out[pid] = (name, min(127, max(0, program)), p.findtext("midi-instrument/midi-channel") == "10")
    return out


def document_from_musicxml(path: Path, title: str | None = None, filename: str | None = None) -> UMDSDocument:
    """title wins over the score's own; filename is the last resort."""
    root = _root(path)
    names = _part_names(root)
    measures: list[Measure] = []
    info: dict = {}
    parts = [(names.get(p.get("id") or "", (f"Part_{i + 1}", 0, False)), _read_part(p, measures, info))
             for i, p in enumerate(root.findall("part"))]

    # Each written measure's meter and tempo: what it says, else what held before it on the page.
    meter, bpm = (4, 4), next((m.tempos[min(m.tempos)] for m in measures if m.tempos), None)
    tempo = ({"bpm": bpm, "confidence": 1.0, "source": SOURCE} if bpm
             else {"bpm": 120.0, "confidence": 0.0, "source": "assumed"})
    bpm = tempo["bpm"]
    meters: list[tuple[int, int]] = []
    speeds: list[list[tuple[Fraction, float]]] = []
    for m in measures:
        meter = m.meter or meter
        meters.append(meter)
        m.length = m.length or Fraction(4 * meter[0], meter[1])  # nothing written: a full bar
        speeds.append(sorted({Fraction(0): bpm, **m.tempos}.items()))
        bpm = speeds[-1][-1][1]

    def seconds(i: int, q: Fraction) -> float:
        """From the start of written measure i to q quarter notes into it."""
        t = 0.0
        for k, (at, v) in enumerate(speeds[i]):
            upto = speeds[i][k + 1][0] if k + 1 < len(speeds[i]) else q
            t += float(max(Fraction(0), min(q, upto) - at)) * 60 / v
        return t

    order = play_order(measures)
    starts = [0.0]
    for i in order:
        starts.append(starts[-1] + seconds(i, measures[i].length))
    total = starts[-1]

    tracks = []
    for (track_id, program, percussion), by_measure in parts:
        notes: list[dict] = []
        tied: dict[int, dict] = {}  # pitch -> the note a tie carries on
        for t0, i in zip(starts, order):
            for n in sorted(by_measure[i], key=lambda n: n["on"]) if i < len(by_measure) else []:
                a, b = t0 + seconds(i, n["on"]), t0 + seconds(i, n["on"] + n["dur"])
                held = tied.pop(n["pitch"], None) if n["stop"] else None
                if held and abs(held["start_sec"] + held["duration_sec"] - a) < 1e-6:
                    held["duration_sec"] = b - held["start_sec"]
                else:  # also a tie whose first half isn't played here, e.g. into a second ending
                    held = {"pitch_midi": n["pitch"], "start_sec": a, "duration_sec": b - a}
                    notes.append(held)
                if n["start"]:
                    tied[n["pitch"]] = held
        if not notes or percussion:
            continue
        notes.sort(key=lambda n: (n["start_sec"], n["pitch_midi"]))
        tracks.append({"track_id": track_id, "role": "melody", "instrument": f"gm_program_{program}",
                       "provenance": "human_verified", "algorithm": SOURCE,
                       "notes": [n | {"note_id": f"n_{k + 1:04d}", "cents_offset": 0.0, "confidence": 1.0,
                                      "source": SOURCE} for k, n in enumerate(notes)]})
    if not tracks:
        raise ValueError("the score has no pitched notes")

    beats, chords, sections = [], [], []
    count = 0  # beats since the last barline that started a bar
    for n, (t0, i) in enumerate(zip(starts, order)):
        m, (num, den) = measures[i], meters[i]
        unit = Fraction(4, den)
        size = math.ceil(m.length / unit)
        if n == 0 and m.length < num * unit:
            count = max(0, num - size)  # a pickup: counted back from the first full bar
        elif not m.implicit:
            count = 0
        for k in range(size):
            beats.append({"time_sec": t0 + seconds(i, k * unit), "beat_number": count % num + 1,
                          "is_downbeat": count % num == 0, "confidence": 1.0, "source": SOURCE})
            count += 1
        for q, c in sorted(m.chords.items(), key=lambda e: e[0]):
            t = t0 + seconds(i, min(q, m.length))  # an offset can point past the barline
            if chords and chords[-1]["end_sec"] is None:
                chords[-1]["end_sec"] = t
            if c:
                chords.append(c | {"start_sec": t, "end_sec": None, "confidence": 1.0, "source": SOURCE})
        if m.mark:
            if sections:
                sections[-1]["end_sec"] = t0
            sections.append({"label": m.mark, "start_sec": t0, "end_sec": total, "confidence": 1.0, "source": SOURCE})
    if chords and chords[-1]["end_sec"] is None:
        chords[-1]["end_sec"] = max(total, chords[-1]["start_sec"])
    tracks.insert(0, {"track_id": "score", "role": "chords", "instrument": "score", "provenance": "human_verified",
                      "algorithm": SOURCE, "beats": beats, "notes": [],
                      "chords": [c | {"chord_id": f"ch_{k + 1:03d}"} for k, c in enumerate(chords)],
                      "sections": [s | {"section_id": f"sec_{k + 1:02d}"} for k, s in enumerate(sections)]})

    first = meters[order[0]]
    composer = next((c.text for c in root.findall("identification/creator") if c.get("type") == "composer" and c.text), None)
    own = (root.findtext("work/work-title") or root.findtext("movement-title") or "").strip()
    return UMDSDocument.model_validate({
        "schema_version": SCHEMA_VERSION, "generator": "f0craft-core", "song_id": str(uuid.uuid4()),
        "metadata": {"title": title or own or filename or Path(path).stem, "artist": composer, "duration_sec": total,
                     "source_type": "musicxml", "source_uri": str(Path(path).resolve()), "sample_rate": 48000},
        "global_analysis": {"tempo": tempo, "key": info.get("key"),
                            "time_signature": {"numerator": first[0], "denominator": first[1], "confidence": 1.0,
                                               "source": SOURCE}},
        "tracks": tracks,
    }, strict=False)
