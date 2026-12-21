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
    };
    return all;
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
