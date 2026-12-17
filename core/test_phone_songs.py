"""The phone reads songs with its own code (android/.../SongImport.kt). Its test compares what it
makes of android/app/src/test/resources/songs/* with the .json beside each, which is what we make of
it: this keeps those up to date.

    python -m core.test_phone_songs   # write the songs and their .json again, after changing an importer
"""

import io
import json
import zipfile
from pathlib import Path

import mido

from core.midi_file import document_from_midi
from core.musicxml_file import document_from_musicxml
from core.test_musicxml import ATTRS, TEMPO, n, score

SONGS = Path(__file__).parents[1] / "android/app/src/test/resources/songs"


def made(path: Path) -> dict:
    doc = (document_from_midi if path.suffix == ".mid" else document_from_musicxml)(path)
    d = json.loads(doc.model_dump_json())
    for k in ("song_id", "generator"):
        del d[k]
    del d["metadata"]["source_uri"]
    return d


def test_expected_songs_are_up_to_date():
    songs = [p for p in SONGS.iterdir() if p.suffix != ".json"]
    assert len(songs) >= 4
    for p in songs:
        assert made(p) == json.loads(p.with_name(p.name + ".json").read_text()), p.name


def _midi() -> bytes:
    m = mido.MidiFile(type=1, ticks_per_beat=480)
    M, X = mido.Message, mido.MetaMessage
    m.tracks += [
        mido.MidiTrack([X("set_tempo", tempo=500000), X("time_signature", numerator=3, denominator=4), X("key_signature", key="Ebm"),
                        X("set_tempo", tempo=750000, time=960), X("end_of_track", time=4800)]),
        mido.MidiTrack([M("program_change", channel=2, program=24), M("note_on", channel=2, note=60, velocity=70), M("note_on", channel=2, note=60, velocity=80, time=240),
                        M("note_off", channel=2, note=60, time=240), M("note_on", channel=2, note=60, velocity=0, time=960), M("note_on", channel=2, note=72, velocity=9)]),
        mido.MidiTrack([M("note_on", channel=9, note=38, velocity=99), M("note_off", channel=9, note=38, time=99), M("pitchwheel", channel=0, pitch=99),
                        M("sysex", data=(1, 2, 3)), M("note_on", channel=0, note=40, velocity=127, time=320), M("note_off", channel=0, note=40, time=1000)])]
    out = io.BytesIO()
    m.save(file=out)
    return out.getvalue()


def _score() -> str:
    """Everything the importer knows, in one score: pickup, triplets, ties, chords, repeats with endings, D.S. al coda, tempo changes."""
    def bar(side, inner):
        return f'<barline location="{side}">{inner}</barline>'
    def direction(x, sound=""):
        return f"<direction><direction-type>{x}</direction-type>{sound}</direction>"
    h = "<harmony><root><root-step>{}</root-step><root-alter>{}</root-alter></root><kind>{}</kind>{}</harmony>"
    six = ATTRS.replace("<divisions>2", "<divisions>6")
    lead = [
        '<measure implicit="yes">' + six.format(f=-3, b=3, x="<transpose><chromatic>-2</chromatic></transpose>") + TEMPO.format(90) + n("G4", 6) + "</measure>",
        direction("<rehearsal>A</rehearsal>") + direction("<segno/>") + bar("left", '<repeat direction="forward"/>') + h.format("C", 0, "minor", "")
        + n("C5", 2) + n("D5", 2) + n("E5", 2, alter=-1) + h.format("F", 0, "dominant", "<bass><bass-step>A</bass-step></bass>") + n("F5", 12, tie="start"),
        n("F5", 6, tie="stop") + n("A4", 6, chord=True) + direction("<metronome><beat-unit>quarter</beat-unit><beat-unit-dot/><per-minute>50</per-minute></metronome>")
        + n("G4", 12) + direction("<words>To Coda</words>", '<sound tocoda="coda"/>'),
        bar("left", '<ending number="1" type="start"/>') + n("B4", 18, alter=-1) + bar("right", '<ending number="1" type="stop"/><repeat direction="backward"/>'),
        bar("left", '<ending number="2" type="start"/>') + h.format("B", -1, "major-seventh", "") + n("D5", 18) + bar("right", '<ending number="2" type="stop"/>'),
        n("C4", 9) + "<note><grace/><pitch><step>D</step><octave>4</octave></pitch></note>" + n("C4", 9) + "<backup><duration>18</duration></backup>" + n("E3", 18)
        + direction("<words>D.S.</words>", '<sound dalsegno="segno"/>'),
        direction("<coda/>") + direction("<rehearsal>End</rehearsal>") + "<harmony><kind>none</kind></harmony>" + n("C5", 18)]
    bass = [six.format(f=-3, b=3, x="") + n("C2", 6)] + [n("C3", 10) + n("G2", 8, alter=1)] * 6
    drums = [six.format(f=0, b=3, x="")] + ["<note><unpitched/><duration>18</duration></note>"] * 6
    return score(lead, bass, drums, names=["Trumpet in B", "Trumpet in B", "Drums"])


if __name__ == "__main__":
    SONGS.mkdir(parents=True, exist_ok=True)
    (SONGS / "two_parts.mid").write_bytes(_midi())
    (SONGS / "everything.musicxml").write_text(_score())
    (SONGS / "plain.xml").write_text(score([n("C4", 4) + "<note><rest/><duration>0</duration></note>"]).replace("<part-list>", "<work><work-title> Étude </work-title></work><part-list>"))
    with zipfile.ZipFile(SONGS / "packed.mxl", "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("META-INF/container.xml", '<container><rootfiles><rootfile full-path="a/s.xml"/></rootfiles></container>')
        z.writestr("a/s.xml", _score())
    for p in SONGS.iterdir():
        if p.suffix != ".json":
            p.with_name(p.name + ".json").write_text(json.dumps(made(p), indent=1) + "\n")
    test_expected_songs_are_up_to_date()
