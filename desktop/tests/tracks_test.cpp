// A project's tracks: each action, undone and redone, gives the same saved Edit.
#include "project.hpp"

#include <cassert>

using namespace f0craft;
using namespace f0craft::desk;

// When it last changed is not part of what is saved by undo.
static juce::String saved(Project& p) {
    auto t = p.edit->state.createCopy();
    t.removeProperty("lastSignificantChange", nullptr);
    return t.toXmlString();
}

// `act` once; undo gives what was before, redo what it made.
template <class F>
static void check(Project& p, F act, int line = __builtin_LINE()) {
    const auto before = saved(p);
    act();
    const auto after = saved(p);
    if (after == before) std::fprintf(stderr, "no change at line %d\n", line);
    assert(after != before);
    p.undo();
    assert(saved(p) == before);
    p.redo();
    assert(saved(p) == after);
}

static std::vector<te::AudioTrack*> shown(Project& p) {
    std::vector<te::AudioTrack*> v;
    for (auto* t : p.tracks()) if (t != p.keys.get()) v.push_back(t);
    return v;
}

int main() {
    const juce::ScopedJuceInitialiser_GUI juce_;
    te::Engine engine(std::make_unique<te::PropertyStorage>("f0craft-tracks-test"), nullptr, std::make_unique<Behaviour>());
    auto pr = Project::empty(engine, 100);
    auto& p = *pr;

    check(p, [&] { p.add_audio_track("One"); });
    check(p, [&] { p.add_midi_track("Two"); });
    auto v = shown(p);
    assert(v.size() == 2);
    auto& a = *v[0];
    auto& b = *v[1];

    check(p, [&] { p.rename_track(a, "Bass"); });
    check(p, [&] { p.set_track_colour(a, juce::Colour(0xffe05a5a)); });
    check(p, [&] { p.set_mute(a, true); });
    check(p, [&] { p.set_solo(a, true); });
    check(p, [&] { p.set_arm(a, true); });
    check(p, [&] { p.set_volume(a, -6.0f); });
    juce::Thread::sleep(700);
    check(p, [&] { p.set_pan(a, 0.5f); });
    juce::Thread::sleep(700);
    check(p, [&] { p.move_track(b, 0); });
    assert(shown(p)[0] == &b);
    check(p, [&] { p.duplicate_track(a); });
    assert(shown(p).size() == 3);
    check(p, [&] { p.remove_track(b); });
    assert(shown(p).size() == 2);

    // A volume drag is one step.
    juce::Thread::sleep(700);
    const auto before = saved(p);
    p.set_volume(a, -3.0f), p.set_volume(a, -4.0f), p.set_volume(a, -5.0f);
    p.undo();
    assert(saved(p) == before);
    return 0;
}
