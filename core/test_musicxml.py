"""MusicXML -> UMDS: what is played, when, in what order."""

import zipfile

import pytest

from core.scoring.chord_scorer import triad
from core.musicxml_file import Measure, document_from_musicxml, play_order


def n(p, dur, *, chord=False, tie="", alter=0):
    ties = "".join(f'<tie type="{t}"/>' for t in tie.split())
    return (f"<note>{'<chord/>' if chord else ''}<pitch><step>{p[0]}</step><alter>{alter}</alter><octave>{p[1]}</octave>"
            f"</pitch><duration>{dur}</duration>{ties}</note>")


ATTRS = ("<attributes><divisions>2</divisions><key><fifths>{f}</fifths><mode>major</mode></key>"
         "<time><beats>{b}</beats><beat-type>4</beat-type></time>{x}</attributes>")
TEMPO = '<direction><sound tempo="{}"/></direction>'


def score(*parts, names=None):
    names = names or [f"Part {i}" for i in range(len(parts))]
    heads = "".join(f'<score-part id="P{i}"><part-name>{x}</part-name></score-part>' for i, x in enumerate(names))
    body = "".join(f'<part id="P{i}">' + "".join(m if m.startswith("<measure") else f"<measure>{m}</measure>" for m in ms)
                   + "</part>" for i, ms in enumerate(parts))
    return f"<?xml version='1.0'?><score-partwise><part-list>{heads}</part-list>{body}</score-partwise>"


def read(tmp_path, xml, name="s.musicxml"):
    (tmp_path / name).write_text(xml)
    return document_from_musicxml(tmp_path / name)


def heard(track):
    return [(x.pitch_midi, round(x.start_sec, 4), round(x.duration_sec, 4)) for x in track.notes]


def test_notes_pickup_chord_voices_and_ties(tmp_path):
    d = read(tmp_path, score([
        '<measure implicit="yes">' + ATTRS.format(f=0, b=3, x="") + TEMPO.format(60) + n("G4", 2) + "</measure>",
        n("C4", 2) + n("E4", 2, chord=True) + n("G4", 4, tie="start")
        + "<backup><duration>6</duration></backup>" + n("C3", 6),
        n("G4", 2, tie="stop") + "<note><rest/><duration>2</duration></note>" + n("F4", 2, alter=1)]))
    lead, t = d.tracks
    assert heard(t) == [(67, 0, 1), (48, 1, 3), (60, 1, 1), (64, 1, 1), (67, 2, 3), (66, 6, 1)]
    assert [b.beat_number for b in lead.beats] == [3, 1, 2, 3, 1, 2, 3]  # the pickup is beat 3
    assert [b.time_sec for b in lead.beats if b.is_downbeat] == [1, 4]
    assert d.metadata.duration_sec == 7 and d.global_analysis.time_signature.numerator == 3
    assert all(x.velocity is None and x.confidence == 1 for x in t.notes)


def test_rest_at_the_end_of_a_bar_counts(tmp_path):
    rest = "<note><rest/><duration>{}</duration></note>"
    d = read(tmp_path, score([ATTRS.format(f=0, b=4, x="") + TEMPO.format(60) + n("C4", 2) + rest.format(6), n("D4", 8)]))
    assert heard(d.tracks[1]) == [(60, 0, 1), (62, 4, 4)]


def test_tempo_changes_inside_a_bar_move_every_part(tmp_path):
    d = read(tmp_path, score(
        [ATTRS.format(f=0, b=4, x="") + TEMPO.format(120) + n("C4", 4) + TEMPO.format(60) + n("D4", 4), n("E4", 8)],
        [ATTRS.format(f=0, b=4, x="") + n("C3", 8), n("G3", 8)]))
    assert heard(d.tracks[1]) == [(60, 0, 1), (62, 1, 2), (64, 3, 4)]
    assert heard(d.tracks[2]) == [(48, 0, 3), (55, 3, 4)]


def test_unknown_tempo_is_marked_as_assumed(tmp_path):
    t = read(tmp_path, score([n("C4", 4)])).global_analysis.tempo
    assert (t.bpm, t.confidence, t.source) == (120, 0, "assumed")
    mark = ("<direction><direction-type><metronome><beat-unit>quarter</beat-unit><beat-unit-dot/>"
            "<per-minute>c. 80</per-minute></metronome></direction-type></direction>")
    assert read(tmp_path, score([mark + n("C4", 4)])).global_analysis.tempo.bpm == 120  # dotted quarter = 80


def test_transposing_part_sounds_at_concert_pitch(tmp_path):
    x = "<transpose><diatonic>-1</diatonic><chromatic>-2</chromatic></transpose>"  # B flat trumpet
    harmony = "<harmony><root><root-step>D</root-step></root><kind>minor-seventh</kind></harmony>"
    d = read(tmp_path, score([ATTRS.format(f=2, b=4, x=x) + harmony + n("D5", 8)]))
    assert d.tracks[1].notes[0].pitch_midi == 72
    assert d.global_analysis.key.root == "C" and d.tracks[0].chords[0].symbol == "Cm7"


def test_chords_sections_and_percussion(tmp_path):
    h = "<harmony><root><root-step>{}</root-step><root-alter>{}</root-alter></root><kind>{}</kind>{}</harmony>"
    mark = "<direction><direction-type><rehearsal>{}</rehearsal></direction-type></direction>"
    drum = "<note><unpitched/><duration>4</duration></note>"  # no <divisions> here: in quarter notes
    d = read(tmp_path, score(
        [ATTRS.format(f=-1, b=4, x="") + TEMPO.format(60) + mark.format("Verse") + h.format("F", 0, "major", "") + n("F4", 4)
         + h.format("B", -1, "dominant", "<bass><bass-step>D</bass-step></bass>") + n("B4", 4, alter=-1),
         mark.format("Chorus") + "<harmony><kind>none</kind></harmony>" + n("C4", 8)], [drum, drum], names=["Lead/Vox", "Drums"]))
    lead = d.tracks[0]
    assert [(c.symbol, c.root, c.quality, c.bass, c.start_sec, c.end_sec) for c in lead.chords] == [
        ("F", "F", "maj", None, 0, 2), ("Bb7/D", "Bb", "7", "D", 2, 4)]
    assert [(s.label, s.start_sec, s.end_sec) for s in lead.sections] == [("Verse", 0, 4), ("Chorus", 4, 8)]
    assert [t.track_id for t in d.tracks] == ["score", "Lead_Vox"]  # drums left out


def M(**k):
    return Measure(**{a: frozenset(v) if a == "ending" else v for a, v in k.items()})


@pytest.mark.parametrize("ms,played", [
    ([M(), M(forward=True), M(backward=2), M()], "012123"),
    ([M(backward=3), M()], "0001"),
    ([M(), M(ending={1}, backward=2), M(ending={2}), M()], "01023"),
    ([M(), M(ending={1, 2}, backward=2), M(ending={3}), M()], "0101023"),
    ([M(), M(ending={1}, backward=2), M()], "0102"),
    ([M(backward=2), M(), M(backward=2)], "001212"),                  # the second repeat starts after the first
    ([M(), M(ending={1}, backward=2), M(ending={2}), M(), M(backward=2)], "010234" "34"),
    ([M(fine=True), M(dacapo=True), M()], "010"),
    ([M(backward=2), M(dacapo=True)], "00101"),                       # no repeats after the D.C.
    ([M(), M(segno=True), M(tocoda=True), M(dalsegno=True), M(coda=True), M()], "0123" "12" "45"),
    ([M(), M(ending={1}, backward=2), M(ending={2}, dacapo=True)], "0102" "02"),
])
def test_play_order(ms, played):
    assert "".join(map(str, play_order(ms))) == played


def test_repeats_are_played_out(tmp_path):
    rep = '<barline><repeat direction="backward"/></barline>'
    d = read(tmp_path, score([ATTRS.format(f=0, b=4, x="") + TEMPO.format(60) + n("C4", 8) + rep, n("D4", 8)]))
    assert heard(d.tracks[1]) == [(60, 0, 4), (60, 4, 4), (62, 8, 4)]


def test_mxl_and_unreadable_files(tmp_path):
    xml = score([n("C4", 4)])
    with zipfile.ZipFile(tmp_path / "s.mxl", "w") as z:
        z.writestr("META-INF/container.xml", '<container><rootfiles><rootfile full-path="a/s.xml"/></rootfiles></container>')
        z.writestr("a/s.xml", xml)
    assert len(document_from_musicxml(tmp_path / "s.mxl").tracks[1].notes) == 1
    note = "<measure><note><pitch><step>{}</step><octave>{}</octave></pitch><duration>{}</duration></note></measure>"
    for bad in ("", "<html/>", "<score-timewise/>", score([]), score([note.format("H", 4, 1)]), score([note.format("C", 99, 1)]),
                score([note.format("C", 4, "1e999")]), score([note.format("C", 4, 1000000)]), score([note.format("C", 4, "x")]),
                score(["<attributes><divisions>0</divisions></attributes>" + n("C4", 1)]),
                '<!DOCTYPE a [<!ENTITY b "c">]>' + score([n("C4", 4)]).split("?>")[1],
                score([n("C4", 4) + '<barline><repeat direction="backward" times="9999999"/></barline>'])):
        with pytest.raises(ValueError):
            read(tmp_path, bad)
    (tmp_path / "b.mxl").write_bytes(b"PK broken")
    with pytest.raises(ValueError):
        document_from_musicxml(tmp_path / "b.mxl")


@pytest.mark.parametrize("kind, degrees, symbol, quality, triad_is", [
    ("major", [(9, 0, "add")], "Cadd9", "majadd9", "maj"), ("minor", [(9, 0, "add")], "Cmadd9", "minadd9", "min"),
    ("dominant", [(5, -1, "alter"), (9, 1, "add")], "C7b5#9", "7b5#9", "maj"), ("major", [(11, 1, "add")], "C(#11)", "maj#11", "maj"),
    ("suspended-fourth", [(7, 0, "add")], "C7sus4", "7sus4", "sus4"), ("major", [(3, 0, "subtract")], "Cno3", "majno3", "maj")])
def test_chord_degrees(tmp_path, kind, degrees, symbol, quality, triad_is):
    ds = "".join(f"<degree><degree-value>{v}</degree-value><degree-alter>{a}</degree-alter><degree-type>{t}</degree-type></degree>" for v, a, t in degrees)
    h = f"<harmony><root><root-step>C</root-step></root><kind>{kind}</kind>{ds}</harmony>"
    d = read(tmp_path, score([ATTRS.format(f=0, b=4, x="") + h + n("C4", 8)]))
    c = next(c for t in d.tracks for c in t.chords)
    assert (c.symbol, c.quality, triad(c)) == (symbol, quality, (0, triad_is))


def test_absurd_chord_degree_is_refused(tmp_path):
    h = ("<harmony><root><root-step>C</root-step></root><kind>major</kind><degree><degree-value>5</degree-value>"
         "<degree-alter>999999999</degree-alter><degree-type>alter</degree-type></degree></harmony>")
    with pytest.raises(ValueError, match="chord degree"):
        read(tmp_path, score([ATTRS.format(f=0, b=4, x="") + h + n("C4", 8)]))
