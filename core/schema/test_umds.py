import json
import os
import subprocess
from pathlib import Path

import pytest
from pydantic import ValidationError

from core.schema.umds import UMDSDocument, load

ROOT = Path(__file__).resolve().parents[2]
EXAMPLE = ROOT / "test-data/umds/spec_example.f0c"
BUILD = Path(os.environ.get("F0CRAFT_BUILD_DIR", ROOT / "build"))


def example() -> dict:
    return json.loads(EXAMPLE.read_text())


def cpp_roundtrip(path: Path) -> dict:
    exe = BUILD / "engine-rt/umds_roundtrip"
    assert exe.exists(), f"build the C++ targets first (missing {exe})"
    out = subprocess.run([exe, path], check=True, capture_output=True, text=True)
    return json.loads(out.stdout)


def test_spec_example_validates():
    doc = load(EXAMPLE)
    note = doc.tracks[0].notes[0]
    assert note.cents_offset == -18.5 and note.confidence == 0.91 and note.source == "mic_yinfft"
    assert doc.tracks[0].chords[0].alternatives[0].symbol == "Eb6"


def test_python_roundtrip_is_lossless():
    doc = load(EXAMPLE)
    again = UMDSDocument.model_validate_json(doc.model_dump_json())
    assert again == doc


def test_cpp_roundtrip_matches_python(tmp_path):
    canonical = load(EXAMPLE).model_dump(mode="json")
    src = tmp_path / "in.f0c"
    src.write_text(json.dumps(canonical))
    assert cpp_roundtrip(src) == canonical


def test_cpp_accepts_minimal_doc_and_python_accepts_cpp_output(tmp_path):
    d = example()
    d.pop("global_analysis")
    for t in d["tracks"]:
        for k in ("sections", "beats", "chords"):
            t.pop(k)
    src = tmp_path / "min.f0c"
    src.write_text(json.dumps(d))
    out = cpp_roundtrip(src)
    assert UMDSDocument.model_validate(out, strict=False) == UMDSDocument.model_validate_json(json.dumps(d))


def test_cpp_rejects_missing_required_field(tmp_path):
    d = example()
    del d["tracks"][0]["notes"][0]["pitch_midi"]
    src = tmp_path / "bad.f0c"
    src.write_text(json.dumps(d))
    with pytest.raises(subprocess.CalledProcessError):
        cpp_roundtrip(src)


def _mutate(path, value):
    d = example()
    *keys, last = path
    node = d
    for k in keys:
        node = node[k]
    if value is KeyError:
        del node[last]
    else:
        node[last] = value
    return json.dumps(d)


NOTE = ("tracks", 0, "notes", 0)


@pytest.mark.parametrize(
    "path,value",
    [
        (("schema_version",), "2.0.0"),
        (("song_id",), "not-a-uuid"),
        ((*NOTE, "pitch_midi"), 128),
        ((*NOTE, "velocity"), -1),
        ((*NOTE, "confidence"), 1.2),
        ((*NOTE, "cents_offset"), -300.5),
        ((*NOTE, "cents_offset"), 50.1),
        ((*NOTE, "pitch_midi"), "69"),  # strict: no string coercion
        ((*NOTE, "source"), KeyError),  # provenance fields are required
        ((*NOTE, "confidence"), KeyError),
        ((*NOTE, "surprise"), 1),  # unknown fields rejected
        (("tracks", 0, "provenance"), "guessed"),
        (("tracks", 0, "chords", 0, "end_sec"), 1.0),  # end before start
        (("tracks", 0, "chords", 0, "alternatives", 0, "confidence"), KeyError),
        (("global_analysis", "time_signature", "denominator"), 3),
        (("tracks", 0, "notes", 0, "instrument_meta", "breath"), "suck"),
    ],
)
def test_invalid_documents_rejected(path, value):
    with pytest.raises(ValidationError):
        UMDSDocument.model_validate_json(_mutate(path, value))


def test_duplicate_note_ids_rejected():
    d = example()
    notes = d["tracks"][0]["notes"]
    notes.append(dict(notes[0]))
    with pytest.raises(ValidationError):
        UMDSDocument.model_validate_json(json.dumps(d))
