#include "note_edit.hpp"

#include <cassert>
#include <cmath>
#include <set>

using namespace f0craft;
using namespace f0craft::desk;

static bool near(double a, double b) { return std::abs(a - b) < 1e-9; }

int main() {
    const double beat = .5, step = beat / 4;  // 120 bpm, sixteenths
    umds::Note n;
    n.start_sec = .16, n.duration_sec = .2;  // grid points .125 and .25; end .36 is near .375

    for (const auto [strength, start] : {std::pair{0.0, .16}, {.5, .1425}, {1.0, .125}}) {
        auto x = n;
        quantize(x, step, {Quantize::starts, strength, .5});
        assert(near(x.start_sec, start));
        assert(near(x.duration_sec, .2));  // starts only: the length stays
    }
    {
        auto x = n;
        quantize(x, step, {Quantize::ends, 1, .5});
        assert(near(x.start_sec, .16) && near(x.start_sec + x.duration_sec, .375));
        x = n;
        quantize(x, step, {Quantize::both, 1, .5});
        assert(near(x.start_sec, .125) && near(x.start_sec + x.duration_sec, .375));
    }
    {  // triplets: eighth triplets are a third of a beat
    	const double t = grid_seconds("1/8T", beat);
        assert(near(t, beat / 3));
        auto x = n;
        x.start_sec = .17;
        quantize(x, t, {Quantize::starts, 1, .5});
        assert(near(x.start_sec, beat / 3));
    }
    {  // swing: the second point of a pair is late; .667 puts it two thirds in
        const double eighth = grid_seconds("1/8", beat);
        assert(near(on_grid(.25, eighth, .5), .25));
        assert(near(on_grid(.25, eighth, 2.0 / 3), .25 + eighth / 3));
        assert(near(on_grid(.01, eighth, 2.0 / 3), 0));
        auto x = n;
        x.start_sec = .3;
        quantize(x, eighth, {Quantize::starts, 1, 2.0 / 3});
        assert(near(x.start_sec, .25 + eighth / 3));
    }
    {  // legato
        umds::Note a, b, c;
        a.start_sec = 0, a.duration_sec = .1, b.start_sec = .5, b.duration_sec = .1, c.start_sec = 1, c.duration_sec = .1;
        make_legato({&c, &a, &b});
        assert(near(a.duration_sec, .5) && near(b.duration_sec, .5) && near(c.duration_sec, .1));
    }
    {  // the clipboard: new ids, every other detail kept
        umds::Note a;
        a.note_id = "a", a.pitch_midi = 60, a.cents_offset = 12, a.start_sec = 2, a.duration_sec = .5, a.velocity = 77, a.confidence = .4, a.source = "basic_pitch";
        a.pitch_contour = std::vector<umds::ContourPoint>(2);
        auto b = a;
        b.note_id = "b", b.start_sec = 3;
        NoteBoard board;
        copy_notes(board, {b, a});
        int k = 0;
        const auto p = paste_notes(board, 10, [&] { return "new" + std::to_string(k++); });
        assert(p.size() == 2);
        assert(near(p[0].start_sec, 11) && near(p[1].start_sec, 10));
        std::set<std::string> ids;
        for (const auto& x : p) {
            ids.insert(x.note_id);
            assert(x.note_id != "a" && x.note_id != "b");
            assert(x.pitch_midi == 60 && near(x.cents_offset, 12) && near(x.duration_sec, .5) && x.velocity == 77);
            assert(near(x.confidence, .4) && x.source == "basic_pitch" && x.pitch_contour && x.pitch_contour->size() == 2);
        }
        assert(ids.size() == 2);
    }
    return 0;
}
