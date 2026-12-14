"""Grounded lesson generator (spec §3.5).

The LLM never sees audio or a bare song title. It gets: the focus phrase of the verified
reference track (picked deterministically: the 8-note window with the most problems in the
session report), what happened to each of its notes, the report summary, nearby chords, and
the harp's complete layout. It answers in a fixed JSON schema.

Every drill note is then checked by code (core.harmonica): the note name parses, the pitch
occurs in the song's reference track (no invented material), and the tab sounds that pitch on
this harp. Errors go back to the model (up to MAX_ATTEMPTS); drills still failing are dropped,
so no unverified tab reaches the UI. `verification` reports first-attempt accuracy too.
"""

from __future__ import annotations

import copy
import json
import re

from core.harmonica import KEY_OFFSET, note_name, parse_tab, positions, tabs_for, verify_tab, verify_track
from core.schema.umds import Track, UMDSDocument
from core.tutor import llm

PHRASE = 8
MAX_ATTEMPTS = 3
NAMES = {"C": 0, "D": 2, "E": 4, "F": 5, "G": 7, "A": 9, "B": 11}

SCHEMA = {
    "type": "object",
    "properties": {
        "feedback": {"type": "string"},
        "drills": {"type": "array", "items": {
            "type": "object",
            "properties": {
                "title": {"type": "string"},
                "instructions": {"type": "string"},
                "notes": {"type": "array", "items": {
                    "type": "object",
                    "properties": {"note": {"type": "string"}, "tab": {"type": "string"}, "beats": {"type": "number"}},
                    "required": ["note", "tab", "beats"]}},
            },
            "required": ["title", "instructions", "notes"]}},
    },
    "required": ["feedback", "drills"],
}


def parse_note(name: str) -> int | None:
    """'E4', 'C#5', 'Bb3' -> MIDI; None if it isn't a note name."""
    m = re.fullmatch(r"\s*([A-Ga-g])([#b♯♭]?)(-?\d)\s*", name or "")
    if not m:
        return None
    acc = {"#": 1, "♯": 1, "b": -1, "♭": -1}.get(m[2], 0)
    return 12 * (int(m[3]) + 1) + NAMES[m[1].upper()] + acc


def _base(note_id: str) -> str:
    return note_id.split("#")[0]  # looped reports suffix the pass: n_0003#2


def focus(reference: Track, report: dict) -> tuple[list, dict]:
    """The PHRASE consecutive reference notes with the most trouble, and each note's outcomes."""
    notes = sorted(reference.notes, key=lambda n: n.start_sec)
    tol = report.get("tolerance_ms", 75.0)
    outcome: dict[str, list[dict]] = {}
    for e in report.get("notes", []):
        outcome.setdefault(_base(e["ref_note_id"]), []).append(e)

    def trouble(n) -> float:
        w = 0.0
        for e in outcome.get(n.note_id, []):
            if e["status"] == "missed":
                w += 1
            else:
                w += 0.5 * min(1.0, abs(e.get("timing_offset_ms", 0)) / tol)
                if e.get("cents_error") is not None:
                    w += 0.5 * min(1.0, abs(e["cents_error"]) / (30 if e.get("bent") else 25))
        return w

    w = [trouble(n) for n in notes]
    best = max(range(max(1, len(notes) - PHRASE + 1)), key=lambda i: sum(w[i:i + PHRASE]), default=0)
    return notes[best:best + PHRASE], outcome


def _describe(e: list[dict]) -> str:
    if not e:
        return "not reached in the take"
    parts = []
    for x in e:
        if x["status"] == "missed":
            parts.append("missed")
        else:
            dt = x.get("timing_offset_ms", 0)
            s = "on time" if abs(dt) < 20 else f"{abs(dt):.0f} ms {'late' if dt > 0 else 'early'}"
            if x.get("cents_error") is not None and abs(x["cents_error"]) >= 10:
                s += f", {abs(x['cents_error']):.0f} cents {'sharp' if x['cents_error'] > 0 else 'flat'}"
            parts.append(s)
    return "; ".join(parts)


def build_prompt(doc: UMDSDocument, reference: Track, report: dict, key: str, difficulty: int) -> tuple[list, list]:
    phrase, outcome = focus(reference, report)
    g = doc.global_analysis
    lines = [f"Song: {doc.metadata.title}" + (f", {g.tempo.bpm:.0f} BPM" if g.tempo else "")
             + (f", key {g.key.root} {g.key.mode}" if g.key else "") + ".",
             f"Instrument: 10-hole Richter diatonic harmonica in {key}. Tab: 4 = hole 4 blow, -4 = hole 4 draw, "
             "each ' is one semitone of bend (-3'' = hole 3 draw bent a whole step).",
             "Every playable note on this harp (note: tabs):"]
    by_pitch: dict[int, list[str]] = {}
    for p in positions(key):
        by_pitch.setdefault(p["midi"], []).append(p["tab"])
    lines += [f"  {note_name(m)}: {' or '.join(t)}" for m, t in by_pitch.items()]
    if phrase:
        lines.append(f"Focus phrase from the reference melody ({phrase[0].start_sec:.2f}-"
                     f"{phrase[-1].start_sec + phrase[-1].duration_sec:.2f} s), and how the student played it:")
    for i, n in enumerate(phrase, 1):
        tabs = tabs_for(n.pitch_midi, key)
        lines.append(f"  {i}. {note_name(n.pitch_midi)} (tab {' or '.join(tabs) if tabs else 'not playable on this harp'})"
                     f", lasting {n.duration_sec:.2f} s: {_describe(outcome.get(n.note_id, []))}")
    s = report["summary"]
    t = s["timing_ms"]
    lines.append(f"Whole take: {s['matched']} of {s['reference_notes']} notes matched, {s['extra']} extra notes"
                 + (f", timing {t['mean']:+.0f} ms on average ({'dragging' if t['mean'] > 0 else 'rushing'}),"
                    f" spread {t['std']:.0f} ms" if t["mean"] is not None else "") + ".")
    if s.get("intonation"):
        i = s["intonation"]
        for kind in ("steady", "bent"):
            if i[f"{kind}_rms_cents"] is not None:
                lines.append(f"Intonation on {kind} notes: {i[f'{kind}_rms_cents']:.0f} cents RMS "
                             f"({'within' if i[f'{kind}_pass'] else 'outside'} the target).")
    if phrase:
        lo, hi = phrase[0].start_sec, phrase[-1].start_sec + phrase[-1].duration_sec
        chords = [c for tr in doc.tracks for c in tr.chords if c.end_sec > lo and c.start_sec < hi]
        if chords:
            lines.append("Chords under the phrase (estimated): " + ", ".join(
                f"{c.symbol} ({c.start_sec:.1f}-{c.end_sec:.1f} s)" for c in chords[:8]))
    allowed = sorted({n.pitch_midi for n in reference.notes if tabs_for(n.pitch_midi, key)})
    lines.append(
        f"Write: (1) feedback, 2-4 sentences, about this take, using only the facts above; (2) two or three drills "
        f"for difficulty {difficulty} of 5 that practise the focus phrase or pieces of it. Each drill note gives the "
        f"note name (like E4), its tab from the list above, and its length in beats. Use only these notes: "
        f"{', '.join(note_name(m) for m in allowed)}.")
    messages = [{"role": "system", "content": "You are a harmonica teacher. Use only the facts you are given. "
                                              "Never make up notes, chords or tabs. Answer with JSON only."},
                {"role": "user", "content": "\n".join(lines)}]
    return messages, phrase


def check(answer: dict, allowed: set[int], key: str) -> tuple[list[list[str]], int, int]:
    """Per drill, its errors; plus (tabs checked, tabs correct)."""
    per_drill, total, ok = [], 0, 0
    for d in answer.get("drills", []):
        errs = []
        notes = d.get("notes") or []
        if not notes:
            errs.append("a drill has no notes")
        for k, n in enumerate(notes, 1):
            total += 1
            midi = parse_note(str(n.get("note", "")))
            if midi is None:
                errs.append(f"note {k} {n.get('note')!r} is not a note name like E4")
                continue
            if midi not in allowed:
                errs.append(f"note {k} {note_name(midi)} is not in this song's melody")
                continue
            if err := verify_tab(str(n.get("tab", "")).strip(), midi, key):
                errs.append(f"note {k}: {err}")
                continue
            if not 0 < float(n.get("beats", 0)) <= 8:
                errs.append(f"note {k}: beats must be between 0 and 8")
                continue
            ok += 1
        per_drill.append(errs)
    return per_drill, total, ok


def to_track(i: int, drill: dict, key: str, bpm: float, model: str) -> Track:
    beat, t, notes = 60.0 / bpm, 0.0, []
    for k, n in enumerate(drill["notes"], 1):
        tab = parse_tab(str(n["tab"]).strip())
        dur = float(n["beats"]) * beat
        notes.append({"note_id": f"d{i}_n{k:03d}", "pitch_midi": parse_note(n["note"]), "cents_offset": 0.0,
                      "start_sec": t, "duration_sec": dur, "confidence": 1.0, "source": "f0craft_tutor_verified",
                      "instrument_meta": {"instrument": f"harmonica_diatonic_{key}", "hole": tab["hole"],
                                          "breath": tab["breath"], "bend_semitones": tab["bend"],
                                          "articulation": "vibrato" if tab["vibrato"] else None}})
        t += dur
    return Track.model_validate({"track_id": f"drill_{i}", "role": "melody", "instrument": f"harmonica_diatonic_{key}",
                                 "provenance": "algorithmic", "algorithm": f"f0craft_tutor:{model}", "notes": notes},
                                strict=False)


def make_lesson(doc: UMDSDocument, reference: Track, report: dict, key: str = "C", difficulty: int = 2,
                chat=llm.chat, model: str | None = None) -> dict:
    if key not in KEY_OFFSET:
        raise ValueError(f"unknown harp key {key!r}")
    model = model or llm.MODEL
    messages, phrase = build_prompt(doc, reference, report, key, difficulty)
    allowed = {n.pitch_midi for n in reference.notes if tabs_for(n.pitch_midi, key)}
    # Constrain decoding to the song's note names and real tab tokens; pairing them up is still the model's job.
    schema = copy.deepcopy(SCHEMA)
    props = schema["properties"]["drills"]["items"]["properties"]["notes"]["items"]["properties"]
    props["note"]["enum"] = [note_name(m) for m in sorted(allowed)]
    props["tab"]["enum"] = sorted({t for m in allowed for t in tabs_for(m, key)})
    first = None
    answer: dict = {"feedback": "", "drills": []}
    errors: list[list[str]] = []
    attempts = 0
    for attempts in range(1, MAX_ATTEMPTS + 1):
        raw = chat(messages, schema, model=model)
        try:
            answer = json.loads(raw)
        except json.JSONDecodeError:
            answer = {"feedback": "", "drills": []}
            errors = [["the answer was not valid JSON"]]
        else:
            errors, total, ok = check(answer, allowed, key)
            if first is None:
                first = {"tabs": total, "correct": ok}
            if not any(errors) and answer.get("drills"):
                break
        problems = [f"drill {i + 1}: {e}" for i, errs in enumerate(errors) for e in errs] or ["give at least one drill"]
        messages += [{"role": "assistant", "content": raw},
                     {"role": "user", "content": "These problems were found:\n" + "\n".join(problems)
                      + "\nReturn the complete JSON again with every problem fixed."}]

    bpm = doc.global_analysis.tempo.bpm if doc.global_analysis.tempo else 90.0
    tempo = bpm * (0.5 + 0.1 * difficulty)  # practice slower than the song at low difficulty
    drills, rejected = [], 0
    for i, (d, errs) in enumerate(zip(answer.get("drills", []), errors), 1):
        if errs:
            rejected += 1
            continue
        track = to_track(len(drills) + 1, d, key, tempo, model)
        if errs := verify_track([n.model_dump() for n in track.notes], key):  # re-check what actually ships
            raise RuntimeError(f"verified drill failed its final check: {errs}")
        drills.append({"title": d["title"], "instructions": d["instructions"],
                       "tabs": " ".join(str(n["tab"]).strip() for n in d["notes"]), "tempo_bpm": tempo,
                       "track": json.loads(track.model_dump_json())})
    delivered = sum(len(d["track"]["notes"]) for d in drills)
    return {
        "feedback": answer.get("feedback", ""),
        "focus": {"start_sec": phrase[0].start_sec if phrase else None,
                  "end_sec": phrase[-1].start_sec + phrase[-1].duration_sec if phrase else None,
                  "notes": [{"note": note_name(n.pitch_midi), "tabs": tabs_for(n.pitch_midi, key)} for n in phrase]},
        "harmonica_key": key,
        "drills": drills,
        "model": model,
        "verification": {"attempts": attempts, "first_attempt_tabs": (first or {}).get("tabs", 0),
                         "first_attempt_correct": (first or {}).get("correct", 0), "drills_rejected": rejected,
                         "tabs_delivered": delivered},
    }
