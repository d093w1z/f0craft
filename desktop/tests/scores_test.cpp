// Scores: a score written as MusicXML is read by core's importer with the same pitches and beats (16ths,
// triplets, a tie over a bar line, a chord, a long note under a melody); the notes below the hidden limit are
// left out and counted; a tab marks what the instrument cannot play.
#include "scores.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>

using namespace f0craft;
using namespace f0craft::desk;

static umds::Note note(int pitch, double beat, double beats, double confidence = 1) {
    umds::Note n;
    n.pitch_midi = pitch, n.start_sec = beat * 0.5, n.duration_sec = beats * 0.5, n.confidence = confidence;  // 120 bpm
    return n;
}

int main() {
    std::vector<umds::Note> notes{
        note(60, 0, 4),                    // a whole note under the rest
        note(72, 0, 0.25), note(74, 0.25, 0.75), note(76, 1, 1),
        note(64, 2, 1.0 / 3), note(65, 2 + 1.0 / 3, 1.0 / 3), note(67, 2 + 2.0 / 3, 1.0 / 3),
        note(69, 3.5, 2),                  // over the bar line
        note(48, 5, 1), note(55, 5, 1), note(52, 5, 1),  // a chord
        note(71, 6.75, 0.25),
        note(80, 7, 1, 0.2),               // hidden
    };
    ScoreOptions o;
    o.hide = 0.5;
    const auto s = score_of(notes, o);
    assert(s.left_out == 1);

    const std::string dir = std::string(std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp") + "/f0craft-scores-test";
    assert(std::system(("mkdir -p " + dir).c_str()) == 0);
    std::ofstream(dir + "/a.musicxml") << s.text;
    const std::string py = std::string("cd ") + F0CRAFT_ROOT + " && PYTHONPATH=. .venv/bin/python -c \""
        "import sys\n"
        "from core.musicxml_file import document_from_musicxml\n"
        "d = document_from_musicxml(sys.argv[1])\n"
        "[print(n.pitch_midi, n.start_sec, n.duration_sec) for t in d.tracks for n in t.notes]\" " + dir + "/a.musicxml > " + dir + "/out.txt";
    assert(std::system(py.c_str()) == 0);

    std::vector<std::array<double, 3>> got, want;
    std::ifstream in(dir + "/out.txt");
    for (double p, a, b; in >> p >> a >> b;) got.push_back({p, a, b});
    for (const auto& n : notes) if (n.confidence >= o.hide) want.push_back({double(n.pitch_midi), n.start_sec, n.duration_sec});
    const auto key = [](const auto& a, const auto& b) { return a[1] != b[1] && std::abs(a[1] - b[1]) > 1e-4 ? a[1] < b[1] : a[0] < b[0]; };
    std::sort(got.begin(), got.end(), key), std::sort(want.begin(), want.end(), key);
    assert(got.size() == want.size());
    for (std::size_t i = 0; i < got.size(); ++i)
        for (int k = 0; k < 3; ++k) assert(std::abs(got[i][k] - want[i][k]) < 1e-3);

    ScoreOptions h;
    h.kind = ScoreOptions::harmonica_tab;
    const auto t = score_of({note(60, 0, 1), note(63, 1, 1), note(64, 4, 1), note(67, 4, 1)}, h);
    assert(t.unplayable == 1);
    assert(t.text.find("×") != std::string::npos);
    assert(t.text.find("Bar 2:") != std::string::npos && t.text.find("+") != std::string::npos);
    ScoreOptions g;
    g.kind = ScoreOptions::guitar_tab;
    const auto u = score_of({note(40, 0, 1), note(20, 1, 1)}, g);
    assert(u.unplayable == 1 && u.text.find("6:0") != std::string::npos);
}
