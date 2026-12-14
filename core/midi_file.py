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
