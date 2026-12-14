// Vibrato vs. intentional bend classifier (spec §3.2) over a sliding window of
// MIDI-fractional pitch p(t) = 69 + 12 log2(f0 / A4). Fixed storage, no allocation.
#pragma once

#include <array>
#include <cstddef>
#include <optional>

namespace f0craft::dsp {

enum class PitchState { Unpitched, Transition, Stable, Vibrato, Bend };

const char* to_string(PitchState s);

struct ClassifierConfig {
    double hop_sec = 256.0 / 48000.0;
    double window_sec = 0.250;
    double min_window_sec = 0.120;    // classify once this much of a note has been heard
    double stable_dev = 0.25;         // max |p - mean|, semitones
    double vibrato_max_net = 0.30;    // |Δp_net| below this
    double vibrato_min_rate = 4.0, vibrato_max_rate = 8.0;  // Hz
    double vibrato_min_p2p = 0.25, vibrato_max_p2p = 0.80;  // semitones
    double vibrato_min_fit_r2 = 0.80;  // share of the window's variance the vibrato fit explains
    double bend_min_net = 0.65;        // |Δp_net| at least this
    double bend_hold_sec = 0.120;      // displaced at least this long
    double bend_max_reversal = 0.15;   // tolerated wobble against the bend direction
    double note_jump = 0.50;           // one-frame step this large starts a new note
};

class BendClassifier {
public:
    static constexpr std::size_t kMaxFrames = 256;

    explicit BendClassifier(ClassifierConfig cfg = {});

    // One call per analysis frame; nullopt = unpitched frame.
    PitchState push(std::optional<double> midi_float) noexcept;

    // Sign of the current window's net displacement (-1 bending down, +1 up, 0 flat).
    int direction() const noexcept { return direction_; }
    void reset() noexcept { count_ = 0; direction_ = 0; bend_level_.reset(); }

private:
    double at(std::size_t i) const noexcept { return buf_[(head_ + kMaxFrames - count_ + i) % kMaxFrames]; }
    PitchState classify() noexcept;
    bool fit_vibrato(std::size_t n, double mean) const noexcept;

    // Candidate vibrato rates 3..9 Hz in 0.25 Hz steps (wider than the 4-8 Hz band so
    // out-of-band oscillation fits there and is rejected).
    static constexpr std::size_t kRates = 25;
    static constexpr double rate_hz(std::size_t r) { return 3.0 + 0.25 * double(r); }

    ClassifierConfig cfg_;
    std::size_t window_, min_window_, hold_frames_;
    std::array<double, kMaxFrames> buf_{};
    std::array<std::array<double, kMaxFrames>, kRates> sin_{}, cos_{};
    std::size_t head_ = 0, count_ = 0;
    int direction_ = 0;
    std::optional<double> bend_level_;  // pitch where the current bend was detected
};

}  // namespace f0craft::dsp
