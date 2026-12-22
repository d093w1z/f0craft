// The list editor: a hole retyped changes the note and keeps its details; an impossible one is refused with a
// reason; CSV, .f0c, MusicXML and the tab text each read back with the same notes.
#include "listedit.hpp"
#include "music.hpp"
#include "scores.hpp"

#include <array>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <fstream>

using namespace f0craft;
using namespace f0craft::desk;

static umds::Note note(int pitch, double beat, double beats) {
    umds::Note n;
    n.note_id = "n" + std::to_string(pitch) + "_" + std::to_string(int(beat * 4));
    n.pitch_midi = pitch, n.start_sec = beat * .5, n.duration_sec = beats * .5, n.confidence = .8, n.source = "mic";
    n.cents_offset = 12.5, n.velocity = 90;
    return n;
}

int main() {
    auto n = note(60, 0, 1);
    n.pitch_contour = std::vector<umds::ContourPoint>{{0, 261.6, 0}};
    const auto r = retype(n, "harmonica", "C", "-4");
    assert(r.ok && r.note.pitch_midi != 60);
    assert(harp_tab(r.note.pitch_midi, "C") == std::string("\xE2\x88\x92" "4"));
    assert(r.note.confidence == .8 && r.note.source == "mic" && r.note.cents_offset == 12.5 && r.note.pitch_contour);
    assert(retype(n, "harmonica", "C", "4").note.pitch_midi != r.note.pitch_midi);
    const auto bad = retype(n, "harmonica", "C", "1'");
    assert(!bad.ok && !bad.why.empty() && bad.note.pitch_midi == 60);
    assert(!retype(n, "harmonica", "C", "11").ok);
    assert(retype(n, "guitar", "C", "3:5").note.pitch_midi == 55 + 5);
    assert(!retype(n, "guitar", "C", "3:40").ok && !retype(n, "guitar", "C", "7:1").ok && !retype(n, "guitar", "C", "x").ok);
    assert(retype(n, "voice", "C", "D4").note.pitch_midi == 62 && !retype(n, "voice", "C", "H9").ok);
    assert(set_length(n, .25).note.duration_sec == .25 && !set_length(n, 0).ok);

    std::vector<umds::Note> notes{note(60, 0, 1), note(64, 1, 1), note(67, 2, .5), note(72, 3, 1)};
    notes[1].velocity.reset();
    notes[2].pitch_contour = std::vector<umds::ContourPoint>{{0, 392, 0}, {.1, 393, 4}};
    const auto same = [&](const std::vector<umds::Note>& g, bool all) {
        assert(g.size() == notes.size());
        for (std::size_t i = 0; i < g.size(); ++i) {
            assert(g[i].note_id == notes[i].note_id && g[i].pitch_midi == notes[i].pitch_midi && g[i].velocity == notes[i].velocity);
            assert(std::abs(g[i].start_sec - notes[i].start_sec) < 1e-9 && std::abs(g[i].duration_sec - notes[i].duration_sec) < 1e-9);
            assert(g[i].confidence == notes[i].confidence && g[i].source == notes[i].source && g[i].cents_offset == notes[i].cents_offset);
            if (all) assert(g[i].pitch_contour.has_value() == notes[i].pitch_contour.has_value());
        }
    };
    same(notes_from_csv(notes_csv(notes)), false);
    same(notes_from_f0c(notes_f0c(notes)), true);

    ScoreOptions o;
    const auto x = score_of(notes, o);
    const std::string dir = std::string(std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp") + "/f0craft-tablist-test";
    assert(std::system(("mkdir -p " + dir).c_str()) == 0);
    std::ofstream(dir + "/a.musicxml") << x.text;
    const std::string py = std::string("cd ") + F0CRAFT_ROOT + " && PYTHONPATH=. .venv/bin/python -c \""
        "import sys\n"
        "from core.musicxml_file import document_from_musicxml\n"
        "d = document_from_musicxml(sys.argv[1])\n"
        "[print(n.pitch_midi, n.start_sec, n.duration_sec) for t in d.tracks for n in t.notes]\" " + dir + "/a.musicxml > " + dir + "/out.txt";
    assert(std::system(py.c_str()) == 0);
    std::ifstream in(dir + "/out.txt");
    std::size_t k = 0;
    for (double p, a, b; in >> p >> a >> b; ++k)
        assert(p == notes[k].pitch_midi && std::abs(a - notes[k].start_sec) < 1e-3 && std::abs(b - notes[k].duration_sec) < 1e-3);
    assert(k == notes.size());

    // the tab text: each note's hole, in order
    o.kind = ScoreOptions::harmonica_tab;
    const auto t = score_of(notes, o);
    assert(t.unplayable == 0);
    std::size_t at = 0;
    for (const auto& m : notes) {
        const auto h = harp_tab(m.pitch_midi, "C");
        assert(h);
        at = t.text.find(*h, at);
        assert(at != std::string::npos);
        at += h->size();
    }
}
