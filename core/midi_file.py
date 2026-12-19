"""Standard MIDI file -> UMDS document: one track per pitched channel (channel 10, General MIDI
percussion, is skipped: its note numbers are drum sounds). A MIDI file is authored data, not
an estimate: provenance human_verified, confidence 1, algorithm midi_file.
"""

from __future__ import annotations

import uuid
from collections import defaultdict
from pathlib import Path

import mido

from core.schema.umds import SCHEMA_VERSION, Track, UMDSDocument

KEYS = {"C", "C#", "Db", "D", "D#", "Eb", "E", "F", "F#", "Gb", "G", "G#", "Ab", "A", "A#", "Bb", "B"}


def tracks_from_midi(path: Path, prefix: str = "midi") -> tuple[list[Track], dict]:
    """(tracks, info) where info has duration_sec, bpm, time_signature, key (each may be None)."""
    mid = mido.MidiFile(path)
    held: dict[tuple[int, int], list[tuple[float, int]]] = defaultdict(list)
    notes: dict[int, list[dict]] = defaultdict(list)
    info: dict = {"bpm": None, "time_signature": None, "key": None}
    programs: dict[int, int] = {}
    t = 0.0
    for msg in mid:  # merged tracks, delta times in seconds
        t += msg.time
        if msg.type == "set_tempo" and info["bpm"] is None:
            info["bpm"] = mido.tempo2bpm(msg.tempo)
        elif msg.type == "time_signature" and info["time_signature"] is None:
            info["time_signature"] = (msg.numerator, msg.denominator)
        elif msg.type == "key_signature" and info["key"] is None:
            info["key"] = msg.key
        elif msg.type == "program_change":
            programs.setdefault(msg.channel, msg.program)
        elif msg.type in ("note_on", "note_off") and msg.channel != 9:
            k = (msg.channel, msg.note)
            if msg.type == "note_on" and msg.velocity > 0:
                held[k].append((t, msg.velocity))
            elif held[k]:
                start, vel = held[k].pop(0)
                notes[msg.channel].append({"pitch_midi": msg.note, "start_sec": start, "duration_sec": t - start,
                                           "velocity": vel})
    info["duration_sec"] = t
    tracks = []
    for ch in sorted(notes):
        ns = sorted(notes[ch], key=lambda n: (n["start_sec"], n["pitch_midi"]))
        tracks.append(Track.model_validate({
            "track_id": f"{prefix}_ch{ch + 1}", "role": "melody", "instrument": f"gm_program_{programs.get(ch, 0)}",
            "provenance": "human_verified", "algorithm": "midi_file",
            "notes": [n | {"note_id": f"n_{i + 1:04d}", "cents_offset": 0.0, "confidence": 1.0, "source": "midi_file"}
                      for i, n in enumerate(ns)],
        }, strict=False))
    return tracks, info


def document_from_midi(path: Path, title: str | None = None) -> UMDSDocument:
    tracks, info = tracks_from_midi(path)
    g: dict = {}
    if info["bpm"]:
        g["tempo"] = {"bpm": info["bpm"], "confidence": 1.0, "source": "midi_file"}
    if info["time_signature"]:
        g["time_signature"] = {"numerator": info["time_signature"][0], "denominator": info["time_signature"][1],
                               "confidence": 1.0, "source": "midi_file"}
    if info["key"]:
        root, minor = info["key"].rstrip("m"), info["key"].endswith("m")
        if root in KEYS:
            g["key"] = {"root": root, "mode": "minor" if minor else "major", "confidence": 1.0, "source": "midi_file"}
    return UMDSDocument.model_validate({
        "schema_version": SCHEMA_VERSION, "generator": "f0craft-core", "song_id": str(uuid.uuid4()),
        "metadata": {"title": title or Path(path).stem, "duration_sec": info["duration_sec"], "source_type": "midi_file",
                     "source_uri": str(Path(path).resolve()), "sample_rate": 48000},
        "global_analysis": g, "tracks": tracks,
    }, strict=False)


# --- UMDS -> Standard MIDI file ---------------------------------------------------------------

TICKS = 480
BEND_RANGE_ST = 12  # set on each bent channel (RPN 0): sung slides and harmonica bends pass ±2
# General MIDI programs for the instruments the analysis names; anything else plays as a piano.
PROGRAMS = {"vocals": 53, "bass": 33, "guitar": 25, "piano": 0, "other": 0, "harmonica": 22}


def _monophonic(notes) -> bool:
    ends = [n.start_sec + n.duration_sec for n in notes]
    return all(notes[i + 1].start_sec >= ends[i] - 1e-3 for i in range(len(notes) - 1))


def cut(doc: UMDSDocument, start: float, end: float) -> UMDSDocument:
    """The song between two places, beginning at 0: the notes that start there, shortened at its end."""
    def spans(items):
        return [x.model_copy(update={"start_sec": max(x.start_sec, start) - start, "end_sec": min(x.end_sec, end) - start})
                for x in items if x.start_sec < end - 1e-6 and x.end_sec > start + 1e-6]

    def part(t):
        notes = [n.model_copy(update={"start_sec": max(0.0, n.start_sec - start), "duration_sec": min(n.duration_sec, end - n.start_sec)})
                 for n in t.notes if start - 0.03 <= n.start_sec < end - 0.03]  # one a little early on the first beat belongs to it
        return t.model_copy(update={"notes": notes, "chords": spans(t.chords), "sections": spans(t.sections)})
    return doc.model_copy(update={"tracks": [part(t) for t in doc.tracks]})


def midi_from_document(doc: UMDSDocument, track_ids: list[str] | None = None) -> mido.MidiFile:
    """A type-1 MIDI file: a conductor track (tempo, meter, sections as markers, chord symbols as
    text) and one track per part with notes, each on its own channel (skipping 10, percussion).
    Note times are the document's seconds at its tempo, so they land where they were heard;
    only the bar grid assumes that tempo holds (ponytail: one tempo; a tempo map from the beats
    if songs drift). Pitch curves become pitch bend on parts that play one note at a time: on a
    part with overlapping notes a bend would move every note sounding, so there only the notes."""
    g = doc.global_analysis
    bpm = g.tempo.bpm if g.tempo else 120.0
    tick = lambda sec: max(0, round(sec * bpm / 60 * TICKS))  # noqa: E731
    mid = mido.MidiFile(type=1, ticks_per_beat=TICKS)

    def track(events: list[tuple[int, int, mido.Message | mido.MetaMessage]], name: str) -> None:
        tr = mido.MidiTrack([mido.MetaMessage("track_name", name=name, time=0)])
        last = 0
        for t, _, msg in sorted(events, key=lambda e: (e[0], e[1])):  # at one tick: offs, bends, then ons
            tr.append(msg.copy(time=t - last))
            last = t
        mid.tracks.append(tr)

    head: list = [(0, 0, mido.MetaMessage("set_tempo", tempo=mido.bpm2tempo(bpm)))]
    if g.time_signature:
        head.append((0, 0, mido.MetaMessage("time_signature", numerator=g.time_signature.numerator,
                                            denominator=g.time_signature.denominator)))
    for t in (t for t in doc.tracks if t.role != "user_take"):  # a chord take isn't the song's lane
        head += [(tick(s.start_sec), 1, mido.MetaMessage("marker", text=s.label)) for s in t.sections]
        head += [(tick(c.start_sec), 1, mido.MetaMessage("text", text=c.symbol)) for c in t.chords]
    track(head, doc.metadata.title or "song")

    parts = [t for t in doc.tracks if t.notes and t.role != "user_take" and not t.track_id.startswith("drill_")
             and (track_ids is None or t.track_id in track_ids)]
    channels = [c for c in range(16) if c != 9]
    for ch, t in zip(channels, parts):  # ponytail: parts past the 15th are left out
        notes = sorted(t.notes, key=lambda n: n.start_sec)
        ev: list = [(0, 0, mido.Message("program_change", channel=ch, program=PROGRAMS.get(t.instrument, 0)))]
        bend = _monophonic(notes) and any(n.pitch_contour or n.cents_offset for n in notes)
        if bend:
            ev += [(0, 0, mido.Message("control_change", channel=ch, control=c, value=v))
                   for c, v in ((101, 0), (100, 0), (6, BEND_RANGE_ST), (38, 0))]
        to_bend = lambda cents: max(-8192, min(8191, round(cents / (BEND_RANGE_ST * 100) * 8192)))  # noqa: E731
        for n in notes:
            on, off = tick(n.start_sec), max(tick(n.start_sec + n.duration_sec), tick(n.start_sec) + 1)
            ev.append((on, 2, mido.Message("note_on", channel=ch, note=n.pitch_midi, velocity=n.velocity or 90)))
            ev.append((off, 0, mido.Message("note_off", channel=ch, note=n.pitch_midi)))
            if bend:
                curve = [(p.t_offset_sec, p.cents) for p in n.pitch_contour] if n.pitch_contour else [(0.0, n.cents_offset)]
                last = None
                for dt, cents in curve:
                    v = to_bend(cents)
                    if last is None or abs(v - last) >= 14:  # ~2 cents at ±12 semitones
                        ev.append((tick(n.start_sec + dt), 1, mido.Message("pitchwheel", channel=ch, pitch=v)))
                        last = v
        track(ev, f"{t.instrument} ({t.track_id})")
    return mid
