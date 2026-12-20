// Which sound card JUCE uses. By JACK, which is also how PipeWire is reached without ALSA's 70 ms. JUCE
// lists every JACK program as a device and takes the first; JACK itself says which are real.
#pragma once

#include <juce_audio_devices/juce_audio_devices.h>

#include <mutex>
#include <string>
#include <vector>

namespace f0craft::desk {

class SoundCard {
public:
    explicit SoundCard(juce::AudioDeviceManager& d) : devices_(d) {}
    ~SoundCard();

    // Message thread. Opens the devices chosen; one that isn't there is stood in for by the first that is.
    void use(const std::string& input, const std::string& output);
    void look();  // once a second: a device came or went. The one chosen is taken again when it is back.

    std::vector<std::string> names(bool capture) const;  // any thread

private:
    bool ask();  // JACK for its real devices; false: nothing to ask
    void open(bool again);  // again: also if nothing changes

    juce::AudioDeviceManager& devices_;
    void* client_ = nullptr;
    mutable std::mutex mu_;
    std::vector<std::string> in_, out_;
    std::string want_in_, want_out_, using_in_, using_out_;
};

}  // namespace f0craft::desk
