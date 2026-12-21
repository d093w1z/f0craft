// One list of actions: ids are unique, no default key is used twice, and a changed key survives a save.
#include "commands.hpp"

#include <cassert>
#include <set>

using namespace f0craft::desk;

int main() {
    const juce::ScopedJuceInitialiser_GUI juce_;
    std::set<juce::CommandID> ids;
    for (const auto& a : actions()) assert(ids.insert(a.id).second);

    // Every view shares the global keys, so one key may be used once in all.
    for (const auto& a : actions())
        for (const auto& b : actions())
            if (a.id != b.id)
                for (const auto& k : a.keys) for (const auto& l : b.keys) assert(!(k == l));

    juce::String kept;
    {
        Actions one;
        one.store = [&](const juce::String& s) { kept = s; };
        assert(one.keys_of(cmd::play) == "Space" && one.keys_of(cmd::palette) == "Ctrl+K");
        assert(one.taken(juce::KeyPress('s', juce::ModifierKeys::commandModifier, 0), cmd::fit) == cmd::save);
        assert(!one.set_key(cmd::fit, juce::KeyPress('s', juce::ModifierKeys::commandModifier, 0)));  // taken
        assert(!one.set_key(cmd::loop, juce::KeyPress(juce::KeyPress::spaceKey)));                     // Space stays Play
        assert(one.set_key(cmd::fit, juce::KeyPress('f')));
        assert(one.set_key(cmd::play, juce::KeyPress('p')));
        assert(one.keys_of(cmd::fit) == "F" && kept.isNotEmpty());
    }
    Actions two;
    two.load(kept);
    assert(two.keys_of(cmd::fit) == "F");
    assert(two.keys().getKeyPressesAssignedToCommand(cmd::play).contains(juce::KeyPress(juce::KeyPress::spaceKey)));
    assert(two.keys().getKeyPressesAssignedToCommand(cmd::play).contains(juce::KeyPress('p')));
    assert(two.keys_of(cmd::undo) == "Ctrl+Z");
    two.reset();
    assert(two.keys_of(cmd::fit) == "Z");
    return 0;
}
