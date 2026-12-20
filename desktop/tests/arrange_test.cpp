// The arrange view's timeline: a time to x and back, zoom at a point, snap, and which clip is at a point.
#include "tracks_view.hpp"

#include <cassert>
#include <cmath>

using namespace f0craft;
using namespace f0craft::desk;

static bool near(double a, double b, double d = 1e-6) { return std::abs(a - b) < d; }

int main() {
    const juce::ScopedJuceInitialiser_GUI juce_;
    te::Engine engine(std::make_unique<te::PropertyStorage>("f0craft-arrange-test"), nullptr, std::make_unique<Behaviour>());
    auto p = Project::empty(engine, 120);
    p->add_midi_track("Bass");  // a part from 0 to 1 s
    auto voice = p->add_audio_track("Voice");
    auto later = voice->insertMIDIClip("Later", {te::TimePosition::fromSeconds(4), te::TimePosition::fromSeconds(6)}, nullptr);

    Lanes l;
    l.tracks = Lanes::of(*p), l.tempo_of(*p->edit);
    assert(l.tracks.size() == 2);  // not the keyboard's own
    assert(near(l.line.beat_len, .5) && l.line.per_bar == 4);

    // A time to x and back, scrolled.
    l.line.pps = 50, l.line.scroll_x = 120;
    assert(l.line.X(0) == float(Lanes::kHead - 120));
    for (const double t : {0.0, 1.25, 7.5, 300.0}) assert(near(l.line.T(l.line.X(t)), t, 1e-4));
    // Zoomed at the pointer: what was under it stays there.
    const double under = l.line.T(500);
    l.line.zoom(2, 500, 1000);
    assert(l.line.pps == 100 && near(l.line.T(500), under, .01));
    l.line.zoom(1e9, 500, 1000);
    assert(l.line.pps == 640);
    assert(l.line.most(10, 1000) == Lanes::kHead + 6400 - 1000);

    // Snap: to beats of the tempo, to parts of them, to the millisecond, and to beats that were found.
    assert(near(l.line.snap(1.13, 1), 1) && near(l.line.snap(1.13, 4), 1.125) && near(l.line.snap(1.1234, 0), 1.123) && near(l.line.snap(1.13, 4, true), 1.13));
    assert(l.line.snap(-3, 1) == 0);
    const std::vector<umds::Beat> found = {{0, 1, true, 1, ""}, {.6, 2, false, 1, ""}, {1.4, 3, false, 1, ""}};
    l.line.beats = &found;
    assert(near(l.line.snap(1.1, 1), 1.4) && near(l.line.snap(.95, 2), 1.0) && near(l.line.snap(9.1, 1), 9.4));  // on past the last, a beat as long as the last
    l.line.beats = nullptr;

    // Which clip is at a point.
    l.line = Timeline{50, 0, Lanes::kHead}, l.line.beat_len = .5;
    const auto at = [&](double t, int lane) { return l.clip_at({l.line.X(t), float(l.top(std::size_t(lane)) + Lanes::kLane / 2)}); };
    assert(at(.5, 0) == p->parts[0].clip.get());
    assert(at(5, 1) == later.get());
    assert(at(3, 1) == nullptr && at(6.5, 1) == nullptr && at(.5, 1) == nullptr && at(.5, 2) == nullptr);
    assert(l.clip_at({10, float(l.top(0) + 10)}) == nullptr);           // on the header
    assert(l.clip_at({l.line.X(.5), Lanes::kRuler - 4.0f}) == nullptr);  // on the ruler
    l.scroll_y = Lanes::kLane;  // the second lane at the top
    assert(at(5, 1) == later.get() && l.index_at(float(Lanes::kRuler + 2)) == 1);
    assert(l.clip_at({l.line.X(5), float(Lanes::kRuler + 2)}) == later.get());
    return 0;
}
