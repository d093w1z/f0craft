// Our engine on Tracktion's sound card connection: a callback beside Tracktion's on the same device, so
// that LiveSession hears the microphone and MIDI as on JACK, and plays clicks. The song itself plays in
// Tracktion; its transport says what song time a sample is.
#pragma once

#include "audio/engine_core.hpp"
#include "project.hpp"

#include <juce_audio_devices/juce_audio_devices.h>

#include <mutex>

namespace f0craft::desk {

class Ears final : public audio::EngineCore, juce::AudioIODeviceCallback, juce::MidiInputCallback {
public:
    // Its callback goes before Tracktion's: what Tracktion plays next is then this period, whatever the
    // device manager did since.
    // card: what chooses the devices; null for a pretend one.
    explicit Ears(te::Engine& e, class SoundCard* card = nullptr);
    ~Ears() override;

    // The project whose transport tells song time; null before that project goes. Message thread, and
    // again after a change of speed.
    void follow(Project* p);
    // Tracktion plays on from where it was put, as the callback saw since the last follow(). Any thread.
    bool rolling() const noexcept { return now().playing; }
    // What is recorded: it hears each period from now on; null to let go, after which it is heard no more.
    void tape(class Recorder* r);
    // The microphone in the output, to hear oneself. Any thread.
    void monitor(bool on) noexcept { monitor_ = on; }

    std::int64_t sample_to_epoch_us(std::uint64_t) const override { return 0; }
    std::uint32_t reported_capture_latency() const override { return in_latency_.load(); }
    std::uint32_t reported_playback_latency() const override { return out_latency_.load(); }
    Links links() const override;
    bool reconnect() override { return false; }  // JUCE opens the device again itself
    std::vector<Device> devices(bool capture) const override;
    void use_audio(const std::string& input_port, const std::string& output_device) override;
    Choice choice() const override;
    double song_time(std::uint64_t s) const noexcept override;

    void audioDeviceAboutToStart(juce::AudioIODevice* d) override;
    void audioDeviceStopped() override;
    void audioDeviceIOCallbackWithContext(const float* const* in, int ins, float* const* out, int outs, int n, const juce::AudioIODeviceCallbackContext&) override;
    void handleIncomingMidiMessage(juce::MidiInput*, const juce::MidiMessage& m) override;

private:
    bool place(audio::JamParams& p) const override;

    // Where the transport was at master sample t0: a sample of Tracktion's timeline, at the device's rate.
    struct Now {
        std::uint64_t t0 = 0;
        std::int64_t at = 0, loop_from = 0, loop_to = 0;
        double rate = 1;  // song seconds per timeline second
        bool playing = false, looping = false;
    };
    Now now() const noexcept;
    void publish(const Now& n) noexcept;
    static std::int64_t at(const Now& n, std::int64_t later) noexcept;  // the timeline sample `later` samples after n.t0
    // Where Tracktion said it would play this period. In the period it starts or jumps, it settles that
    // only as it plays: a place counts once the next period goes on from it. Callback only.
    Now said_;

    juce::AudioDeviceManager& devices_;
    class SoundCard* card_;
    juce::AudioIODeviceCallback* tracktion_;
    std::atomic<te::EditPlaybackContext*> context_{nullptr};
    std::atomic<bool> busy_{false};  // the callback is using context_ or tape_
    std::atomic<class Recorder*> tape_{nullptr};
    std::atomic<bool> monitor_{false};
    std::atomic<bool> fresh_{false};  // follow() was called: what Tracktion said before counts no more
    std::atomic<double> rate_{1};
    // Now, as a sequence lock: odd while the callback writes it.
    std::atomic<std::uint32_t> seq_{0};
    std::atomic<std::uint64_t> t0_{0};
    std::atomic<std::int64_t> at_{0}, loop_from_{0}, loop_to_{0};
    std::atomic<double> now_rate_{1};
    std::atomic<bool> playing_{false}, looping_{false};

    std::atomic<std::uint32_t> in_latency_{0}, out_latency_{0};
    mutable std::mutex mu_;          // never in the audio callback
    std::string input_, output_;     // the device's names, as it started
    int inputs_ = 0, outputs_ = 0;

    struct Midi { std::uint8_t status, d1, d2; };
    rt::SpscQueue<Midi, 256> keys_;  // MIDI thread -> the callback, which stamps it with the sample clock
    // Callback only: when the card started, by its host time or ours, and the samples it was given since.
    std::int64_t base_ns_ = 0;
    std::uint64_t played_ = 0;
    std::atomic<bool> restart_{true};
    float l_[audio::kMaxBlock] = {}, r_[audio::kMaxBlock] = {};
};

}  // namespace f0craft::desk
