// The web Studio's own tests of bars.ts and live.ts, for their port.
#include "music.hpp"

#include <cassert>
#include <cmath>

using namespace f0craft;
using namespace f0craft::desk;

static std::shared_ptr<const umds::Note> note(int pitch, double start, double length, double confidence = 1, const char* source = "x") {
    umds::Note n;
    n.pitch_midi = pitch, n.start_sec = start, n.duration_sec = length, n.confidence = confidence, n.source = source;
    return std::make_shared<umds::Note>(std::move(n));
}

int main() {
    const auto is = [](double a, double b) { return std::abs(a - b) < 1e-9; };
    assert(is(bar_from(5, -1, {}, 120), 4) && is(bar_from(4.2, -1, {}, 120), 2) && is(bar_from(4, 1, {}, 120), 6) && is(bar_from(.1, -1, {}, 120), 0));
    std::vector<umds::Beat> beats;
    int i = 0;
    for (const double t : {0.5, 1.0, 2.6, 3.0, 4.7}) { umds::Beat b; b.time_sec = t, b.is_downbeat = i++ % 2 == 0; beats.push_back(b); }
    assert(is(bar_from(3.5, -1, beats, 120), 2.6) && is(bar_from(2.7, -1, beats, 120), .5) && is(bar_from(.5, 1, beats, 120), 2.6) && is(bar_from(9, 1, beats, 120), 4.7) && is(bar_from(.6, -1, beats, 120), 0));

    const Notes notes = {note(64, 1, .5), note(67, 1.5, .5)};
    Trail t;
    for (double s = 1; s < 1.35; s += 1.0 / 60) t.extend({64.2}, s, notes);
    for (double s = 1.65; s < 1.8; s += 1.0 / 60) t.extend({55}, s, notes);
    for (double s = 1.8; s < 1.95; s += 1.0 / 60) t.extend({66}, s, notes);
    assert(t.bands.size() == 3 && t.bands[0].p == 64 && t.bands[0].right == Right::yes && t.bands[1].right == Right::octave && t.bands[2].right == Right::no);
    assert(t.bands[0].to - t.bands[0].from > .3 && t.line.size() > 15);
    t.extend({64, 60}, 1, notes);  // a new pass
    assert(t.bands.size() == 2 && t.bands[0].right == Right::yes && t.bands[1].right == Right::no && t.line.empty());

    const auto name = [](int p) { return "n" + std::to_string(p); };
    assert(advice(64, {64}, name) == "n64 ✓" && advice(62, {64}, name) == "n62 ↑ n64" && advice(52, {64}, name) == "n52, an octave low" && advice(88, {64}, name) == "n88, 2 octaves high" && advice(60, {}, name) == "n60");
    const Notes n = {note(1, 0, 1, .2), note(1, 0, 1, .2, "human_edit"), note(1, 0, 1, .5)};
    assert(surer(n, 0).size() == 3 && surer(n, .5).size() == 2 && surer(n, .6).size() == 1);

    assert(newer_version("0.2.0", "v0.10.0") && newer_version("1.2.3", "v2.0.0") && !newer_version("1.2.3", "v1.2.3") && !newer_version("1.2.3", "v1.2.0") && !newer_version("1.2.3", "nightly"));
    assert(note_name(60) == "C4" && harp_tab(62, "C") == "−1" && harp_tab(61, "C") == "−1'" && guitar_spot(64) == std::pair(1, 0));
    assert(chord_tones("C", "maj") == std::vector<int>({60, 64, 67}) && parse_chord("Am7/G")->root == "A" && !parse_chord("hello"));
}
