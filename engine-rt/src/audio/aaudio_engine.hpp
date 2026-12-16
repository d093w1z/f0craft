// The live engine on Android: AAudio streams and the native MIDI interface (Android 10 or later).
//
// AAudio directly, not through Oboe: Oboe takes a lock in every read and counter call, and nothing
// in the audio callback may lock.
//
// The output stream's callback drives everything, and its frame counter is the master clock: after a
// dropout it has moved on by what the hardware played without us. The mic is a second stream, read in
// that callback; its own frame counter, a fixed distance from the master clock, places its samples.
#pragma once

#include "audio/engine_core.hpp"

#include <aaudio/AAudio.h>
#include <amidi/AMidi.h>

#include <map>
#include <memory>
#include <mutex>
#include <optional>

namespace f0craft::audio {

class AAudioEngine final : public EngineCore {
public:
    // Throws if the streams can't be opened; the mic needs the app's permission first.
    explicit AAudioEngine(aaudio_input_preset_t preset = AAUDIO_INPUT_PRESET_UNPROCESSED);
    ~AAudioEngine() override;

    std::int64_t sample_to_epoch_us(std::uint64_t s) const override;
    // When sample `s` reached the speaker or headphones, as far as the system knows; 0 if it doesn't yet.
    std::int64_t heard_at_epoch_us(std::uint64_t s) const;
    std::uint32_t reported_capture_latency() const override;
    std::uint32_t reported_playback_latency() const override;
    Links links() const override;
    bool reconnect() override;
    // Android moves the streams when headphones or a USB interface are plugged in.
    // ponytail: no choice of devices yet; P15's screens need AudioManager's list for it.
    std::vector<Device> devices(bool) const override { return {}; }
    void use_audio(const std::string&, const std::string&) override {}
    Choice choice() const override { return {}; }

    // MIDI, all on the thread that runs the session. The engine releases the device.
    void add_midi(int id, AMidiDevice* device);
    void remove_midi(int id);
    void poll_midi();  // before every LiveSession::tick

    std::string describe() const;  // what the system gave us, for the test's report

private:
    struct CloseStream { void operator()(AAudioStream* s) const; };
    using Stream = std::unique_ptr<AAudioStream, CloseStream>;
    Stream open(aaudio_direction_t direction);
    bool start();  // opens and starts both; false if a stream can't be had now
    void stop();
    void process(float* out, std::uint32_t n) noexcept;
    void read_mic(std::uint32_t n) noexcept;

    // Where the hardware was at one moment, in master samples: playing `played` at time `at_ns`.
    struct Anchor { double played; std::int64_t at_ns; double out_latency, in_latency; };
    void update_anchor();
    std::optional<Anchor> anchor() const;

    aaudio_input_preset_t preset_;
    // "Unprocessed" is about 18 dB quieter than Android's recognition preset: made up for here, so that
    // the trackers' level gate means the same as on the desktop.
    // ponytail: one gain for every phone; set the gate from the room (P15) if phones differ much.
    const float gain_;
    Stream in_, out_;
    std::string error_;
    std::atomic<bool> broken_{false};

    // Callback only.
    enum class Mic { draining, settling, running };
    static constexpr std::uint32_t kPiece = kMaxBlock;
    std::array<float, kPiece> mic_{}, l_{}, r_{};
    std::array<std::int16_t, kPiece> raw_{};
    std::uint64_t next_ = 0;          // master sample after the last period
    bool fresh_ = true;               // first period of this stream
    Mic mic_state_ = Mic::draining;
    std::uint32_t drift_ = 0, window_ = 0;
    std::int64_t ahead_ = 0, skip_ = 0;
    std::int32_t dropouts_ = 0;

    std::atomic<std::int64_t> out_base_{0}, in_base_{0};  // master sample minus the stream's own frame
    std::atomic<bool> synced_{false};
    // Of the lost samples, those that brought the mic back in line: it had lost some itself, or the
    // speaker had paused without saying so.
    std::atomic<std::int64_t> mic_missed_{0}, speaker_paused_{0};
    static_assert(std::atomic<std::int64_t>::is_always_lock_free);

    mutable std::mutex anchor_mu_;  // never taken by the callback
    std::optional<Anchor> anchor_;

    struct MidiIn { AMidiDevice* device; std::vector<AMidiOutputPort*> ports; };
    std::map<int, MidiIn> midi_in_;
    bool midi_lost_ = false;
};

}  // namespace f0craft::audio
