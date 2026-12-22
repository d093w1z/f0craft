// Every action that has a key, in one list: keys, the palette, menus, buttons' tips and Setup read from it.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <string>
#include <vector>

namespace f0craft::desk {

namespace cmd {
enum : juce::CommandID { palette = 1, new_project, save, undo, redo, import, live, studio, setup, play, loop, edit, fit, zoom_in, zoom_out, select_all, remove, clear, split, duplicate, copy, cut, paste, quantize, legato, open, save_as, record_arm, add_track, duplicate_track, remove_track, mute, solo, nudge, octave, follow, snap, rename, export_song, mixer, record, new_recording };
}

struct Action {
    juce::CommandID id;
    const char* name;
    std::vector<juce::KeyPress> keys;  // by default
};
const std::vector<Action>& actions();

// The window's: what each action is called now, whether it is possible now, and doing it. Keys can be changed.
struct Actions : juce::ApplicationCommandTarget {
    Actions();
    ~Actions() override;
    std::function<std::string(juce::CommandID)> name;
    std::function<bool(juce::CommandID)> possible;
    std::function<void(juce::CommandID)> run;
    std::function<void(const juce::String&)> store;  // the changed keys, to keep
    juce::ApplicationCommandManager manager;

    juce::KeyPressMappingSet& keys() const { return *manager.getKeyMappings(); }
    std::string name_of(juce::CommandID) const;
    std::string keys_of(juce::CommandID) const;           // the first, as "Ctrl+Z"; "" if none
    juce::CommandID taken(const juce::KeyPress&, juce::CommandID by) const;  // another action with this key, or 0
    bool set_key(juce::CommandID, const juce::KeyPress&);  // false if the key is taken. Play keeps Space.
    void reset();
    juce::String save() const;
    void load(const juce::String&);

    ApplicationCommandTarget* getNextCommandTarget() override { return nullptr; }
    void getAllCommands(juce::Array<juce::CommandID>&) override;
    void getCommandInfo(juce::CommandID, juce::ApplicationCommandInfo&) override;
    bool perform(const InvocationInfo&) override;

    static Actions* the;  // the window's
};

std::string menu_of(juce::CommandID);  // the menu an action is in: File, Edit, Track, View, Go

std::string key_text(const juce::KeyPress&);
std::string keys_of(juce::CommandID);                       // the window's, or the default
std::string with_keys(const std::string&, juce::CommandID);  // "Undo (Ctrl+Z)"

}  // namespace f0craft::desk
