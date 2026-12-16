// EngineCore on JACK (spec §3.1, thread 1). Under PipeWire this is pipewire-jack; the spec's JUCE
// layer isn't installed, and JACK gives the same callback.
//
// The callback stamps everything with the hardware frame counter (jack_last_frame_time deltas, so
// xruns skip clock values instead of shifting them).
#pragma once

#include "audio/engine_core.hpp"

#include <jack/jack.h>

namespace f0craft::audio {

class JackEngine final : public EngineCore {
public:
    struct Options {
        std::string name = "f0craft-rt";
        std::string input_port;      // connect mic from this port; empty = first physical capture
        std::string output_device;   // play to this device's first two ports; empty = first physical playback
        bool connect_audio = true;   // auto-wire mic and outputs to the hardware (input_port still applies)
        bool connect_midi = true;    // every physical MIDI capture port
    };

    explicit JackEngine(Options opt);
    ~JackEngine();

    std::int64_t sample_to_epoch_us(std::uint64_t s) const override;
    std::uint32_t reported_capture_latency() const override;
    std::uint32_t reported_playback_latency() const override;
    Links links() const override;
    bool reconnect() override;
    std::vector<Device> devices(bool capture) const override;  // a device is a JACK client
    void use_audio(const std::string& input_port, const std::string& output_device) override;
    Choice choice() const override { return {opt_.input_port, opt_.output_device}; }

private:
    static int process_cb(jack_nframes_t n, void* self) { return static_cast<JackEngine*>(self)->process(n); }
    int process(jack_nframes_t n) noexcept;
    std::vector<std::string> physical(const char* type, unsigned long flags) const;
    void wire_outputs(const std::string& device);

    Options opt_;
    // The devices found first when none was chosen, and the ones standing in while those are away.
    std::string home_in_, home_out_, standin_in_, standin_out_;
    int midi_links_ = 0;
    jack_client_t* client_ = nullptr;
    jack_port_t *mic_ = nullptr, *out_l_ = nullptr, *out_r_ = nullptr, *midi_in_ = nullptr;
    // JACK frame time = frame_base_ + master sample (mod 2^32). Changes only when PipeWire moves
    // the node to another driver, whose frame counter is unrelated to the previous one.
    std::atomic<std::uint32_t> frame_base_{0};
    std::atomic<bool> started_{false};
    std::uint32_t last_frame_ = 0, last_n_ = 0;  // callback-private
    std::uint64_t last_t0_ = 0;
};

}  // namespace f0craft::audio
