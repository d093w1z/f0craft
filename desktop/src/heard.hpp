// What the microphone hears, as pitch: a callback beside Tracktion's on the same device, and our tracker
// on a thread of its own, as in f0craft-rt.
#pragma once

#include "dsp/pitch_tracker.hpp"
#include "rt/spsc_queue.hpp"

#include <juce_audio_devices/juce_audio_devices.h>

#include <atomic>
#include <cstring>
#include <thread>

namespace f0craft::desk {

class Heard : public juce::AudioIODeviceCallback {
public:
    struct Pitch { double age_sec; float midi, confidence; };  // how long ago it was played, the sound card's delay included

    ~Heard() override { stop_thread(); }

    // The message thread reads what is new.
    template <class F> void read(F f) {
        dsp::PitchFrame p;
        while (found_.pop(p))
            if (p.pitched) f(Pitch{(double(clock_.load()) - double(p.sample_index) + latency_.load()) / rate_.load(), p.midi_float, p.confidence});
    }
    double latency_ms() const { return 1000.0 * latency_.load() / rate_.load(); }

    void audioDeviceAboutToStart(juce::AudioIODevice* d) override {
        start(d->getCurrentSampleRate(), d->getInputLatencyInSamples() + d->getOutputLatencyInSamples());
    }
    void start(double rate, int latency) {
        stop_thread();
        rate_ = rate, latency_ = latency, stop_ = false;
        thread_ = std::thread([this, rate] { listen(std::uint32_t(rate)); });
    }
    void audioDeviceStopped() override { stop_thread(); }
    void audioDeviceIOCallbackWithContext(const float* const* in, int ins, float* const* out, int outs, int n, const juce::AudioIODeviceCallbackContext&) override {
        for (int c = 0; c < outs; ++c) std::memset(out[c], 0, std::size_t(n) * sizeof(float));  // added to what Tracktion plays
        if (ins > 0 && in[0]) {
            for (int at = 0; at < n;) {
                Block b{.first = clock_.load(std::memory_order_relaxed) + std::uint64_t(at), .n = std::min(n - at, 256), .s = {}};
                std::memcpy(b.s, in[0] + at, std::size_t(b.n) * sizeof(float));
                heard_.push(b);
                at += b.n;
            }
        }
        clock_.fetch_add(std::uint64_t(n), std::memory_order_release);
    }

private:
    struct Block { std::uint64_t first; int n; float s[256]; };

    void listen(std::uint32_t sr) {
        dsp::PitchTracker tracker(dsp::pitch_config("melodic", sr));
        const auto hop = tracker.config().hop_size;
        std::vector<float> buf(hop);
        std::uint32_t have = 0;
        std::uint64_t fed = 0, offset = 0;
        for (Block b; !stop_;) {
            if (!heard_.pop(b)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            offset = b.first - (fed + have);  // the tracker counts from its own beginning
            for (int i = 0; i < b.n; ++i) {
                buf[have++] = b.s[i];
                if (have < hop) continue;
                have = 0, fed += hop;
                dsp::PitchFrame p;
                if (tracker.process(buf.data(), p)) p.sample_index += offset, found_.push(p);
            }
        }
    }
    void stop_thread() {
        stop_ = true;
        if (thread_.joinable()) thread_.join();
    }

    rt::SpscQueue<Block, 256> heard_;
    rt::SpscQueue<dsp::PitchFrame, 1024> found_;
    std::atomic<std::uint64_t> clock_{0};
    std::atomic<double> rate_{48000};
    std::atomic<int> latency_{0};
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

}  // namespace f0craft::desk
