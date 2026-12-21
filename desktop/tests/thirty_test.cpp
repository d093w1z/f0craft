// Thirty everyday actions: each is in a menu and has a default key.
#include "commands.hpp"

#include <cassert>

using namespace f0craft::desk;

int main() {
    const juce::ScopedJuceInitialiser_GUI juce_;
    const juce::CommandID everyday[] = {cmd::new_project, cmd::open, cmd::save, cmd::save_as, cmd::undo, cmd::redo, cmd::import, cmd::play, cmd::loop, cmd::record_arm,
        cmd::add_track, cmd::duplicate_track, cmd::remove_track, cmd::mute, cmd::solo, cmd::split, cmd::duplicate, cmd::cut, cmd::copy, cmd::paste, cmd::remove,
        cmd::select_all, cmd::quantize, cmd::nudge, cmd::octave, cmd::zoom_in, cmd::zoom_out, cmd::fit, cmd::follow, cmd::snap, cmd::rename, cmd::export_song, cmd::palette};
    for (const auto id : everyday) {
        bool found = false;
        for (const auto& a : actions())
            if (a.id == id) found = true, assert(!a.keys.empty());
        assert(found);
        if (id != cmd::palette) assert(!menu_of(id).empty());
    }
    assert(std::size(everyday) >= 30);
    return 0;
}
