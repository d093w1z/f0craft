// 200 random edits of a project, all undone, give the first saved state; all redone, the last.
#include "project.hpp"

#include <cassert>
#include <random>

using namespace f0craft;
using namespace f0craft::desk;

static juce::String saved(Project& p) {
    auto t = p.edit->state.createCopy();
    t.removeProperty("lastSignificantChange", nullptr);
    return t.toXmlString();
}

static std::vector<te::AudioTrack*> shown(Project& p) {
    std::vector<te::AudioTrack*> v;
    for (auto* t : p.tracks()) if (t != p.keys.get()) v.push_back(t);
    return v;
}

int main() {
    const juce::ScopedJuceInitialiser_GUI juce_;
    te::Engine engine(std::make_unique<te::PropertyStorage>("f0craft-undo-test"), nullptr, std::make_unique<Behaviour>());
    auto pr = Project::empty(engine, 100);
    auto& p = *pr;
    p.add_audio_track("Start");
    p.edit->getUndoManager().clearUndoHistory();
    const auto first = saved(p);
    std::mt19937 rng(20240607);
    int made = 0;
    for (int i = 0; i < 200; ++i) {
        auto v = shown(p);
        const int pick = int(rng() % 8);
        auto* t = v.empty() ? nullptr : v[rng() % v.size()];
        if (!t || pick == 0) p.add_audio_track("T" + juce::String(++made));
        else if (pick == 1) p.rename_track(*t, "N" + juce::String(++made));
        else if (pick == 2) p.set_mute(*t, !t->isMuted(false));
        else if (pick == 3) p.set_solo(*t, !t->isSolo(false));
        else if (pick == 4) p.set_track_colour(*t, juce::Colour(juce::uint32(0xff000000 | (rng() & 0xffffff))));
        else if (pick == 5) p.set_bpm(60 + double(rng() % 100) + 0.25);
        else if (pick == 6 && v.size() > 1) p.move_track(*t, int(rng() % v.size()));
        else if (pick == 7 && v.size() > 1) p.remove_track(*t);
        else p.duplicate_track(*t);
    }
    const auto last = saved(p);
    assert(last != first && p.can_undo());
    while (p.can_undo()) p.undo();
    assert(saved(p) == first);
    while (p.can_redo()) p.redo();
    assert(saved(p) == last);
    return 0;
}
