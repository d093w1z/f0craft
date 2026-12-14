"""UMDS v1.0 (Unified Musical Data Schema) models — spec F0C-SPEC-001 §2.

Every derived event keeps `confidence` and `source`; tracks keep `provenance`
and `algorithm`. Nothing here assumes an estimate is ground truth.
"""

from __future__ import annotations

from typing import Annotated, Literal
from uuid import UUID

from pydantic import BaseModel, ConfigDict, Field, model_validator

SCHEMA_VERSION = "1.0.0"

Confidence = Annotated[float, Field(ge=0.0, le=1.0)]
Seconds = Annotated[float, Field(ge=0.0)]
MidiByte = Annotated[int, Field(ge=0, le=127)]
NonEmpty = Annotated[str, Field(min_length=1)]
PitchClass = Literal["C", "C#", "Db", "D", "D#", "Eb", "E", "F", "F#", "Gb", "G", "G#", "Ab", "A", "A#", "Bb", "B"]


class _Strict(BaseModel):
    model_config = ConfigDict(extra="forbid", strict=True, frozen=True)


class _Span(_Strict):
    start_sec: Seconds
    end_sec: Seconds

    @model_validator(mode="after")
    def _ordered(self):
        if self.end_sec < self.start_sec:
            raise ValueError("end_sec must be >= start_sec")
        return self


class Metadata(_Strict):
    title: str
    artist: str | None = None
    duration_sec: Seconds
    source_type: Literal["audio_file", "midi_file", "musicxml", "live_capture"]
    source_uri: str | None = None
    sample_rate: Annotated[int, Field(gt=0)]
    audio_offset_sec: Seconds = 0.0
    tuning_a4_hz: Annotated[float, Field(gt=0.0)] = 440.0
    loudness_lufs: float | None = None  # integrated loudness (ITU-R BS.1770)


class TempoAlternative(_Strict):
    bpm: Annotated[float, Field(gt=0.0)]
    confidence: Confidence
    source: NonEmpty


class Tempo(_Strict):
    bpm: Annotated[float, Field(gt=0.0)]
    confidence: Confidence
    source: NonEmpty
    alternatives: list[TempoAlternative] = []  # e.g. a second tracker's half/double-time reading


class Key(_Strict):
    root: PitchClass
    mode: Literal["major", "minor"]
    confidence: Confidence
    source: NonEmpty


class TimeSignature(_Strict):
    numerator: Annotated[int, Field(ge=1)]
    denominator: Literal[1, 2, 4, 8, 16, 32]
    confidence: Confidence
    source: NonEmpty


class GlobalAnalysis(_Strict):
    tempo: Tempo | None = None
    key: Key | None = None
    time_signature: TimeSignature | None = None


class Section(_Span):
    section_id: NonEmpty
    label: str
    confidence: Confidence
    source: NonEmpty


class Beat(_Strict):
    time_sec: Seconds
    beat_number: Annotated[int, Field(ge=1)]
    is_downbeat: bool
    confidence: Confidence
    source: NonEmpty


class ChordAlternative(_Strict):
    symbol: NonEmpty
    confidence: Confidence
    source: NonEmpty


class Chord(_Span):
    chord_id: NonEmpty
    symbol: NonEmpty
    root: PitchClass
    quality: NonEmpty
    bass: PitchClass | None = None
    confidence: Confidence
    source: NonEmpty
    alternatives: list[ChordAlternative] = []


class ContourPoint(_Strict):
    t_offset_sec: Seconds
    freq_hz: Annotated[float, Field(gt=0.0)]
    cents: float  # relative to pitch_midi; bends may exceed the cents_offset range


class InstrumentMeta(_Strict):
    instrument: NonEmpty
    hole: Annotated[int, Field(ge=1, le=10)] | None = None
    breath: Literal["blow", "draw"] | None = None
    bend_semitones: float | None = None
    articulation: str | None = None
    string: Annotated[int, Field(ge=1, le=12)] | None = None  # fretted strings: 1 = highest
    fret: Annotated[int, Field(ge=0, le=36)] | None = None


class Note(_Strict):
    note_id: NonEmpty
    pitch_midi: MidiByte
    # §2.2: ±50 for standard tuning, down to -300 for sustained harmonica bends.
    cents_offset: Annotated[float, Field(ge=-300.0, le=50.0)]
    start_sec: Seconds
    duration_sec: Seconds
    velocity: MidiByte | None = None
    confidence: Confidence
    source: NonEmpty
    pitch_contour: list[ContourPoint] | None = None  # null for discrete MIDI events
    instrument_meta: InstrumentMeta | None = None


def _unique(items, attr: str, what: str):
    ids = [getattr(i, attr) for i in items]
    if len(ids) != len(set(ids)):
        raise ValueError(f"duplicate {what} ids in track")


class Track(_Strict):
    track_id: NonEmpty
    role: Literal["melody", "chords", "rhythm", "user_take"]
    instrument: NonEmpty
    provenance: Literal["algorithmic", "human_verified", "live_capture"]
    algorithm: str | None = None  # e.g. basic_pitch, chordino, mic_yinfft, usb_midi
    sections: list[Section] = []
    beats: list[Beat] = []
    chords: list[Chord] = []
    notes: list[Note] = []

    @model_validator(mode="after")
    def _ids_unique(self):
        _unique(self.sections, "section_id", "section")
        _unique(self.chords, "chord_id", "chord")
        _unique(self.notes, "note_id", "note")
        return self


class UMDSDocument(_Strict):
    schema_version: Literal["1.0.0"]
    generator: NonEmpty
    song_id: UUID
    metadata: Metadata
    global_analysis: GlobalAnalysis = GlobalAnalysis()
    tracks: list[Track]

    @model_validator(mode="after")
    def _tracks_unique(self):
        _unique(self.tracks, "track_id", "track")
        return self

    def track(self, track_id: str) -> Track:
        return next(t for t in self.tracks if t.track_id == track_id)


def load(path) -> UMDSDocument:
    with open(path, "rb") as f:
        return UMDSDocument.model_validate_json(f.read())
