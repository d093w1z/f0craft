// A note given to the hosted device sounds within a block or two; with the keyboard off, nothing does.
#include "project.hpp"

#include <cassert>

using namespace f0craft;
using namespace f0craft::desk;

constexpr double kRate = 48000;
constexpr int kBlock = 128;

// The first block that is not silent, from a note given in block 0 (none if note < 0); -1 if all are silent.
static int first_sound(te::HostedAudioDeviceInterface& io, int note, int blocks) {
    juce::AudioBuffer<float> b(2, kBlock);
    juce::MidiBuffer m;
    for (int i = 0; i < blocks; ++i) {
        b.clear(), m.clear();
        if (note >= 0 && i == 0) m.addEvent(juce::MidiMessage::noteOn(1, note, juce::uint8(110)), 0);
        io.processBlock(b, m);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(3);  // the engine's own work between blocks, as with a card
        if (b.getMagnitude(0, kBlock) > 1e-4f) return i;
    }
    return -1;
}

int main() {
    const juce::ScopedJuceInitialiser_GUI juce_;
    te::Engine engine(std::make_unique<te::PropertyStorage>("f0craft-keys-test"), nullptr, std::make_unique<Behaviour>());
    auto& io = engine.getDeviceManager().getHostedAudioDeviceInterface();
    io.initialise({.sampleRate = kRate, .blockSize = kBlock, .useMidiDevices = false, .inputChannels = 2, .outputChannels = 2});
    io.prepareToPlay(kRate, kBlock);
    engine.getDeviceManager().dispatchPendingUpdates();
    engine.getDeviceManager().rescanMidiDeviceList();
    juce::MessageManager::getInstance()->runDispatchLoopUntil(300);  // the devices are found on a timer
    auto pr = Project::empty(engine);
    first_sound(io, -1, 100);
    juce::MessageManager::getInstance()->runDispatchLoopUntil(300);

    pr->hear_keys(true, -6);
    first_sound(io, -1, 4);
    const int at = first_sound(io, 60, 16);
    assert(at >= 0 && at <= 1);
    first_sound(io, -1, 400);
    pr->hear_keys(false, -6);
    first_sound(io, -1, 400);
    assert(first_sound(io, 62, 16) == -1);
    return 0;
}
