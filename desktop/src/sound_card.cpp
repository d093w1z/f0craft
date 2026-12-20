#include "sound_card.hpp"

#include <algorithm>

namespace f0craft::desk {

namespace {
// Found when it starts, not linked: the package runs without JACK too.
struct Jack {
    juce::DynamicLibrary lib{"libjack.so.0"};
    template <class F> F get(const char* name) { return reinterpret_cast<F>(lib.getFunction(name)); }
    void* (*open)(const char*, int, int*, ...) = get<decltype(open)>("jack_client_open");
    const char** (*ports)(void*, const char*, const char*, unsigned long) = get<decltype(ports)>("jack_get_ports");
    void (*free)(void*) = get<decltype(free)>("jack_free");
    int (*close)(void*) = get<decltype(close)>("jack_client_close");
    bool there() const { return open && ports && free && close; }
};
Jack& jack() { static Jack j; return j; }
}  // namespace

SoundCard::~SoundCard() { if (client_) jack().close(client_); }

std::vector<std::string> SoundCard::names(bool capture) const { std::lock_guard lk(mu_); return capture ? in_ : out_; }

bool SoundCard::ask() {
    auto& j = jack();
    if (!j.there()) return false;
    constexpr int kDontStart = 1;
    constexpr unsigned long kIn = 1, kOut = 2, kPhysical = 4;
    int status = 0;
    if (!client_) client_ = j.open("f0craft-look", kDontStart, &status);
    if (!client_) return false;
    const auto list = [&](unsigned long side) {
        std::vector<std::string> found;
        if (const char** p = j.ports(client_, nullptr, "32 bit float mono audio", side | kPhysical)) {
            for (int i = 0; p[i]; ++i) {
                const std::string name = juce::String::fromUTF8(p[i]).upToFirstOccurrenceOf(":", false, false).toStdString();
                if (std::find(found.begin(), found.end(), name) == found.end()) found.push_back(name);
            }
            j.free(p);
        }
        return found;
    };
    auto in = list(kOut), out = list(kIn);
    if (in.empty() && out.empty()) j.close(client_), client_ = nullptr;  // PipeWire restarted: asked anew next time
    std::lock_guard lk(mu_);
    in_ = std::move(in), out_ = std::move(out);
    return true;
}

void SoundCard::use(const std::string& input, const std::string& output) {
    want_in_ = input, want_out_ = output;
    ask(), open(true);
}

void SoundCard::look() {
    if (ask()) open(false);
}

void SoundCard::open(bool again) {
    const auto pick = [](const std::vector<std::string>& there, const std::string& want) {
        return std::find(there.begin(), there.end(), want) != there.end() ? want : there.empty() ? "" : there[0];
    };
    const auto in = pick(names(true), want_in_), out = pick(names(false), want_out_);
    if (!again && in == using_in_ && out == using_out_) return;
    using_in_ = in, using_out_ = out;
    if (out.empty()) {  // without JACK: what JUCE finds
        if (!jack().there()) devices_.initialiseWithDefaultDevices(2, 2);
        return;
    }
    if (devices_.getCurrentAudioDeviceType() != "JACK") devices_.setCurrentAudioDeviceType("JACK", true);
    if (auto* t = devices_.getCurrentDeviceTypeObject()) t->scanForDevices();
    devices_.closeAudioDevice();  // the same names again would otherwise change nothing
    auto s = devices_.getAudioDeviceSetup();
    s.inputDeviceName = juce::String(in), s.outputDeviceName = juce::String(out);
    s.useDefaultInputChannels = s.useDefaultOutputChannels = true;
    devices_.setAudioDeviceSetup(s, true);
}

}  // namespace f0craft::desk
