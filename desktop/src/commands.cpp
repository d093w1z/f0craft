#include "commands.hpp"

namespace f0craft::desk {

namespace {
using K = juce::KeyPress;
using M = juce::ModifierKeys;
constexpr int ctrl = M::commandModifier, shift = M::shiftModifier, alt = M::altModifier;
}

const std::vector<Action>& actions() {
    static const std::vector<Action> all = {
        {cmd::palette, "Every command, by name", {K('k', ctrl, 0)}},
        {cmd::new_project, "New project", {K('n', ctrl, 0)}},
        {cmd::new_recording, "New recording", {K('n', ctrl | shift, 0)}},
        {cmd::save, "Save", {K('s', ctrl, 0)}},
        {cmd::undo, "Undo", {K('z', ctrl, 0)}},
        {cmd::redo, "Redo", {K('z', ctrl | shift, 0), K('y', ctrl, 0)}},
        {cmd::import, "Import audio or MIDI", {K('i', ctrl, 0)}},
        {cmd::live, "Go to Live", {K('1', alt, 0)}},
        {cmd::studio, "Go to Studio", {K('2', alt, 0)}},
        {cmd::setup, "Go to Setup", {K('3', alt, 0)}},
        {cmd::play, "Play or stop", {K(K::spaceKey)}},
        {cmd::loop, "Loop on or off", {K('l')}},
        {cmd::edit, "Practise or edit", {K('e')}},
        {cmd::fit, "Fit the whole song", {K('z')}},
        {cmd::zoom_in, "Zoom in", {K('='), K('+'), K('+', shift, 0), K(K::numberPadAdd)}},
        {cmd::zoom_out, "Zoom out", {K('-'), K(K::numberPadSubtract)}},
        {cmd::select_all, "Select all notes", {K('a', ctrl, 0)}},
        {cmd::remove, "Remove the selection", {K(K::deleteKey), K(K::backspaceKey)}},
        {cmd::clear, "Clear the selection", {K(K::escapeKey)}},
        {cmd::split, "Split at the playhead", {K('s')}},
        {cmd::duplicate, "Duplicate", {K('d', ctrl, 0)}},
        {cmd::copy, "Copy", {K('c', ctrl, 0)}},
        {cmd::cut, "Cut", {K('x', ctrl, 0)}},
        {cmd::paste, "Paste at the playhead", {K('v', ctrl, 0)}},
        {cmd::quantize, "Quantize", {K('q')}},
        {cmd::legato, "Make legato", {K('g')}},
        {cmd::open, "Open a project", {K('o', ctrl, 0)}},
        {cmd::save_as, "Save as", {K('s', ctrl | shift, 0)}},
        {cmd::record_arm, "Arm for recording", {K('r', shift, 0)}},
        {cmd::add_track, "Add a track", {K('t', ctrl, 0)}},
        {cmd::duplicate_track, "Duplicate the track", {K('d', ctrl | shift, 0)}},
        {cmd::remove_track, "Remove the track", {K(K::deleteKey, ctrl | shift, 0)}},
        {cmd::mute, "Mute the track", {K('m')}},
        {cmd::solo, "Solo the track", {K('o')}},
        {cmd::nudge, "Nudge the selection later", {K(K::rightKey, alt, 0)}},
        {cmd::octave, "Move the selection an octave up", {K(K::upKey, alt, 0)}},
        {cmd::follow, "Follow the playhead", {K('w')}},
        {cmd::snap, "Snap to the grid", {K('n')}},
        {cmd::rename, "Rename", {K(K::F2Key)}},
        {cmd::export_song, "Export", {K('e', ctrl | shift, 0)}},
        {cmd::mixer, "Show the mixer", {K(K::F9Key)}},
        {cmd::record, "Record", {K('r')}},
    };
    return all;
}

std::string menu_of(juce::CommandID id) {
    switch (id) {
        case cmd::new_project: case cmd::new_recording: case cmd::open: case cmd::save: case cmd::save_as: case cmd::import: case cmd::export_song: return "File";
        case cmd::undo: case cmd::redo: case cmd::select_all: case cmd::remove: case cmd::clear: case cmd::split: case cmd::duplicate: case cmd::copy: case cmd::cut:
        case cmd::paste: case cmd::quantize: case cmd::legato: case cmd::nudge: case cmd::octave: case cmd::rename: return "Edit";
        case cmd::add_track: case cmd::duplicate_track: case cmd::remove_track: case cmd::mute: case cmd::solo: case cmd::record_arm: return "Track";
        case cmd::fit: case cmd::zoom_in: case cmd::zoom_out: case cmd::follow: case cmd::snap: case cmd::mixer: return "View";
        case cmd::play: case cmd::record: case cmd::loop: case cmd::edit: case cmd::live: case cmd::studio: case cmd::setup: return "Go";
        default: return "";
    }
}

Actions* Actions::the = nullptr;

Actions::Actions() {
    manager.registerAllCommandsForTarget(this), manager.setFirstCommandTarget(this);
    if (!the) the = this;
}
Actions::~Actions() { if (the == this) the = nullptr; }

void Actions::getAllCommands(juce::Array<juce::CommandID>& c) { for (const auto& a : actions()) c.add(a.id); }
void Actions::getCommandInfo(juce::CommandID id, juce::ApplicationCommandInfo& i) {
    for (const auto& a : actions())
        if (a.id == id) {
            i.setInfo(juce::String::fromUTF8(a.name), {}, "", 0);
            for (const auto& k : a.keys) i.addDefaultKeypress(k.getKeyCode(), k.getModifiers());
            i.setActive(!possible || possible(id));
        }
}
bool Actions::perform(const InvocationInfo& i) { if (run) run(i.commandID); return true; }

std::string Actions::name_of(juce::CommandID id) const {
    if (name) if (auto s = name(id); !s.empty()) return s;
    for (const auto& a : actions()) if (a.id == id) return a.name;
    return {};
}
std::string Actions::keys_of(juce::CommandID id) const {
    const auto k = keys().getKeyPressesAssignedToCommand(id);
    return k.isEmpty() ? std::string() : key_text(k[0]);
}
juce::CommandID Actions::taken(const juce::KeyPress& k, juce::CommandID by) const {
    const auto id = keys().findCommandForKeyPress(k);
    return id == by ? 0 : id;
}
bool Actions::set_key(juce::CommandID id, const juce::KeyPress& k) {
    if (!k.isValid() || taken(k, id)) return false;
    keys().clearAllKeyPresses(id);
    if (id == cmd::play && !(k == K(K::spaceKey))) keys().addKeyPress(id, K(K::spaceKey));
    keys().addKeyPress(id, k);
    if (store) store(save());
    return true;
}
void Actions::reset() { keys().resetToDefaultMappings(); if (store) store(save()); }
juce::String Actions::save() const { return keys().createXml(true)->toString(juce::XmlElement::TextFormat().singleLine()); }
void Actions::load(const juce::String& s) { if (const auto x = juce::parseXML(s)) keys().restoreFromXml(*x); }

std::string key_text(const juce::KeyPress& k) {
    juce::String s;
    for (auto p : juce::StringArray::fromLines(k.getTextDescription().replace(" + ", "\n"))) {
        if (p == "spacebar") p = "Space";
        else if (p == "escape") p = "Esc";
        s << (s.isEmpty() ? "" : "+") << p.substring(0, 1).toUpperCase() + p.substring(1);
    }
    return s.toStdString();
}
std::string keys_of(juce::CommandID id) {
    if (Actions::the) return Actions::the->keys_of(id);
    for (const auto& a : actions()) if (a.id == id && !a.keys.empty()) return key_text(a.keys[0]);
    return {};
}
std::string with_keys(const std::string& s, juce::CommandID id) { const auto k = keys_of(id); return k.empty() ? s : s + " (" + k + ")"; }

}  // namespace f0craft::desk
