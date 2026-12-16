// Real-time audio/MIDI engine on JACK (spec §3.1, thread 1). Under PipeWire this is
// pipewire-jack; the spec's JUCE layer isn't installed, and JACK gives the same callback.
//
// The callback is the only RT code: it stamps everything with the hardware frame counter
// (jack_last_frame_time deltas, so xruns skip clock values instead of shifting them), pushes mic
// input and MIDI into SPSC queues, and renders reference playback, metronome and the
// calibration burst. It never allocates, locks, logs or makes syscalls.
#pragma once

#include "audio/output_guard.hpp"
#include "rt/spsc_queue.hpp"

#include <jack/jack.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace f0craft::audio {

constexpr std::uint32_t kMaxBlock = 1024;  // a longer JACK period is handed on in pieces of this

struct InputBlock {
    std::uint64_t first_sample;  // master sample clock of s[0]
    std::uint32_t n;
    float s[kMaxBlock];
};

struct MidiEvent {
    std::uint64_t sample;  // master sample clock, sample-accurate within the period
    std::uint8_t status, d1, d2;
};

// Reference audio for jam playback. Written by the control thread only while playback is
// stopped (see JackEngine::stop_jam); read by the callback only while it runs.
struct JamParams {
    std::vector<float> stereo;        // interleaved L/R at the engine rate
    std::vector<float> part;          // optional second stream on the same timeline (the part by a synth)
    std::uint64_t start_sample = 0;   // master clock where song time == loop_start
    std::uint64_t loop_start = 0, loop_end = 0;  // song frames; loop_end > loop_start
    bool loop = false;                // repeat the region; otherwise play it once, then silence
    double bpm = 0;                   // beat grid for clicks; 0 = none
    bool click = true;                // clicks while the song plays; the count-in clicks whenever bpm > 0
    double beat_offset_sec = 0;       // song time of a beat (first downbeat)
    float gain = 0.8f;
    // Song seconds per played second: 0.5 plays at half speed. The audio is already stretched to
    // match (pitch kept, off the audio thread); every field above is in played frames.
    double rate = 1.0;
};

class JackEngine {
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
    JackEngine(const JackEngine&) = delete;
    JackEngine& operator=(const JackEngine&) = delete;

    std::uint32_t sample_rate() const noexcept { return sample_rate_; }
    std::uint32_t buffer_size() const noexcept { return buffer_size_; }
    std::uint64_t clock() const noexcept { return clock_.load(std::memory_order_acquire); }
    // False once the JACK server has gone away: this engine is finished, make another.
    bool alive() const noexcept { return !dead_.load(std::memory_order_acquire); }
    float take_input_peak() noexcept { return input_peak_.exchange(0.0f, std::memory_order_relaxed); }
    std::uint64_t input_drops() const noexcept { return input_drops_.load(std::memory_order_relaxed); }
    std::uint64_t midi_drops() const noexcept { return midi_drops_.load(std::memory_order_relaxed); }
    // Dropouts: samples the sound card played or recorded without us since the start.
    std::uint64_t lost_samples() const noexcept { return lost_.load(std::memory_order_relaxed); }
    // The output guard: periods the limiter held down, and whether the output is muted (NaN or a
    // runaway level reached it; cleared by the next start_jam).
    std::uint64_t limited_periods() const noexcept { return limited_.load(std::memory_order_relaxed); }
    bool output_muted() const noexcept { return out_muted_.load(std::memory_order_relaxed); }

    // CLOCK_REALTIME microseconds at which master sample `s` passed the engine's ports.
    // Non-RT. Lets external tools line engine samples up with their own wall-clock logs.
    std::int64_t sample_to_epoch_us(std::uint64_t s) const;

    // Port latencies JACK reports for the connected hardware, in samples (informational:
    // calibration measures the real round trip).
    std::uint32_t reported_capture_latency() const;
    // Port the mic input is connected to ("" if none): identifies the interface for stored calibration.
    std::string input_device() const;
    std::uint32_t reported_playback_latency() const;

    // What the audio ports are wired to now. A USB device that drops off the bus takes its links
    // with it; reconnect() (non-RT, call about once a second) wires the hardware again once it is
    // back. With no device chosen, another one stands in meanwhile. True if a MIDI source went
    // away since the last call: the notes it held will never be released.
    struct Links {
        int mic = 0, outputs = 0;      // connections of the mic port and of out_L
        std::string mic_port, output_port;
    };
    Links links() const;
    bool reconnect();

    // Physical audio devices (JACK clients) and their ports: capture ports feed the mic input,
    // playback devices take out_L/out_R. Non-RT.
    struct Device { std::string name; std::vector<std::string> ports; };
    std::vector<Device> devices(bool capture) const;
    // Rewire to a capture port and a playback device ("" = the first physical one, as at start). Non-RT.
    void use_audio(const std::string& input_port, const std::string& output_device);
    const Options& options() const noexcept { return opt_; }

    // Calibration burst (1 kHz, Hann-windowed) starting at master sample `at`.
    void schedule_burst(std::uint64_t at) noexcept { burst_at_.store(at, std::memory_order_release); }
    static constexpr std::uint32_t kBurstLen = 480;  // 10 ms at 48 kHz
    const std::array<float, kBurstLen>& burst() const noexcept { return burst_; }

    // Jam playback. start_jam takes ownership of p; stop_jam waits for the callback to let go.
    void start_jam(JamParams p);
    void stop_jam();
    bool playing() const noexcept { return playing_.load(std::memory_order_acquire); }
    // Volumes of the two streams, 0..1, any time, also mid-jam (a crossfader). Ramped per period.
    void set_mix(float stereo, float part) noexcept {
        mix_stereo_.store(stereo, std::memory_order_relaxed);
        mix_part_.store(part, std::memory_order_relaxed);
    }
    // Song position (seconds, on the song's own timeline whatever the rate) at master sample s,
    // or -1 if stopped or still counting in. A jam that doesn't loop stays at the region's end
    // once it has played through.
    double song_time(std::uint64_t s) const noexcept;

    rt::SpscQueue<InputBlock, 256> input;  // ~1.4 s at 256-sample periods
    rt::SpscQueue<MidiEvent, 1024> midi;

private:
    static int process_cb(jack_nframes_t n, void* self) { return static_cast<JackEngine*>(self)->process(n); }
    int process(jack_nframes_t n) noexcept;
    std::vector<std::string> physical(const char* type, unsigned long flags) const;
    void wire_outputs(const std::string& device);
    void render_jam(std::uint64_t t0, float* l, float* r, jack_nframes_t n) noexcept;

    Options opt_;
    // The devices found first when none was chosen, and the ones standing in while those are away.
    std::string home_in_, home_out_, standin_in_, standin_out_;
    int midi_links_ = 0;
    jack_client_t* client_ = nullptr;
    jack_port_t *mic_ = nullptr, *out_l_ = nullptr, *out_r_ = nullptr, *midi_in_ = nullptr;
    std::uint32_t sample_rate_ = 0, buffer_size_ = 0;
    std::atomic<std::uint32_t> period_{0};  // the last period's length: PipeWire may change it
    std::atomic<bool> dead_{false};
    std::array<float, kBurstLen> burst_{};

    std::atomic<std::uint64_t> clock_{0};
    // JACK frame time = frame_base_ + master sample (mod 2^32). Changes only when PipeWire moves
    // the node to another driver, whose frame counter is unrelated to the previous one.
    std::atomic<std::uint32_t> frame_base_{0};
    std::atomic<bool> started_{false};
    std::uint32_t last_frame_ = 0, last_n_ = 0;  // callback-private
    std::uint64_t last_t0_ = 0;
    std::atomic<std::uint64_t> burst_at_{UINT64_MAX};
    std::atomic<std::uint64_t> input_drops_{0}, midi_drops_{0}, lost_{0};
    std::atomic<bool> playing_{false};
    std::atomic<float> mix_stereo_{1.0f}, mix_part_{1.0f};
    std::atomic<float> input_peak_{0.0f};
    OutputGuard guard_{48000};           // audio thread only; rebuilt at the real rate before activation
    std::atomic<bool> out_muted_{false}, unmute_{false};
    std::atomic<std::uint64_t> limited_{0};  // largest |mic sample| since the last take_input_peak()
    static_assert(std::atomic<float>::is_always_lock_free);
    float cur_stereo_ = 1.0f, cur_part_ = 1.0f;  // callback-private: the volumes last rendered
    JamParams jam_;
};

}  // namespace f0craft::audio
