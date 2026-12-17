// The live engine's audio side, without the audio system: the master sample clock, the queues that
// carry mic input and MIDI off the audio thread, and everything that is played (jam, clicks,
// calibration burst). JackEngine drives it on the desktop, AAudioEngine on Android.
//
// The driver's callback is the only RT code. It works out which master sample its period starts at
// and calls begin(), push_midi() and run(), which never allocate, lock, log or make syscalls.
#pragma once

#include "audio/output_guard.hpp"
#include "rt/spsc_queue.hpp"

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
    int beats_per_bar = 0;            // the first beat of each bar clicks higher and louder; 0 = all alike
    float gain = 0.8f;
    // Song seconds per played second: 0.5 plays at half speed. The audio is already stretched to
    // match (pitch kept, off the audio thread); every field above is in played frames.
    double rate = 1.0;
};

class EngineCore {
public:
    explicit EngineCore(std::uint32_t sample_rate = 48000) { set_rate(sample_rate); }
    virtual ~EngineCore() = default;
    EngineCore(const EngineCore&) = delete;
    EngineCore& operator=(const EngineCore&) = delete;

    std::uint32_t sample_rate() const noexcept { return sample_rate_; }
    std::uint32_t buffer_size() const noexcept { return buffer_size_; }
    std::uint64_t clock() const noexcept { return clock_.load(std::memory_order_acquire); }
    // False once the audio system has gone away: this engine is finished, make another.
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

    // --- what only the audio system knows; non-RT ---

    // CLOCK_REALTIME microseconds at which master sample `s` passed the engine's ports. Lets
    // external tools line engine samples up with their own wall-clock logs.
    virtual std::int64_t sample_to_epoch_us(std::uint64_t s) const = 0;
    // Latencies the system reports for the hardware, in samples (informational: calibration
    // measures the real round trip). 0: not known.
    virtual std::uint32_t reported_capture_latency() const = 0;
    virtual std::uint32_t reported_playback_latency() const = 0;

    // What the audio ports are wired to now. A USB device that drops off the bus takes its links
    // with it; reconnect() (non-RT, call about once a second) wires the hardware again once it is
    // back. With no device chosen, another one stands in meanwhile. True if a MIDI source went
    // away since the last call: the notes it held will never be released.
    struct Links {
        int mic = 0, outputs = 0;      // how many devices the mic and the output are connected to
        std::string mic_port, output_port;
    };
    virtual Links links() const = 0;
    virtual bool reconnect() = 0;

    // Physical audio devices and their ports.
    struct Device { std::string name; std::vector<std::string> ports; };
    virtual std::vector<Device> devices(bool capture) const = 0;
    // Use a capture port and a playback device ("" = the first one, as at start).
    virtual void use_audio(const std::string& input_port, const std::string& output_device) = 0;
    struct Choice { std::string input_port, output_device; };
    virtual Choice choice() const = 0;

    // --- playback ---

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

protected:
    // Before the callback runs.
    void set_rate(std::uint32_t sample_rate);

    // The callback, in this order. t0: master sample of the period's first frame. Outputs are
    // overwritten. `in` may be null where the mic comes separately, through push_input. `lost`: samples the hardware moved on without us before this period.
    void begin(std::uint32_t n, std::uint64_t lost) noexcept;
    void push_midi(const MidiEvent& m) noexcept;
    void push_input(std::uint64_t first_sample, const float* in, std::uint32_t n) noexcept;
    void run(std::uint64_t t0, const float* in, float* l, float* r, std::uint32_t n) noexcept;

    std::atomic<bool> dead_{false};
    std::uint32_t sample_rate_ = 48000, buffer_size_ = 0;

private:
    void render_jam(std::uint64_t t0, float* l, float* r, std::uint32_t n) noexcept;

    std::atomic<std::uint32_t> period_{0};  // the last period's length: the system may change it
    std::array<float, kBurstLen> burst_{};
    std::atomic<std::uint64_t> clock_{0};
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
