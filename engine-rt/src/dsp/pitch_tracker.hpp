// Monophonic f0 tracker for harmonica (spec §3.2 signal chain):
// 80 Hz high-pass -> 180-3800 Hz Butterworth band-pass -> RMS gate -> aubio
// YIN (2048 frame / 256 hop) -> confidence threshold -> 3-frame median -> octave guard.
//
// The spec names yinfft, but aubio 0.4.9's yinfft reports confidence 0 for every
// f0 below ~1.3 kHz (and reads a 262 Hz sine ~12 cents sharp), which is most of a
// harmonica's range. yinfast is the same YIN difference function computed by FFT,
// exact on sines with a working confidence, so it is the default.
//
// Runs on the DSP worker thread: process() does not allocate or lock
// (aubio's buffers and FFT plans are created in the constructor).
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string_view>

namespace f0craft::dsp {

struct PitchConfig {
    std::uint32_t sample_rate = 48000;
    std::uint32_t frame_size = 2048;
    std::uint32_t hop_size = 256;
    float hpf_hz = 80.0f;
    float band_lo_hz = 180.0f, band_hi_hz = 3800.0f;
    float gate_dbfs = -45.0f;      // calibrate to the room/mic noise floor
    float min_confidence = 0.75f;  // periodicity below this = unpitched
    float tuning_a4_hz = 440.0f;
    float octave_guard_db = 12.0f; // fold octave jumps this far below the note's peak
    bool overlapping = false;      // notes can ring into each other: see sounding_multiple()
    bool timbre = false;           // fill PitchFrame::bands_db
    const char* method = "yinfast";  // any aubio pitch method: yinfast, yin, yinfft, ...
};

// The tracker's band per instrument: the harmonica's lowest reed (G harp hole 1, 196 Hz)
// allows the spec's 180 Hz; a guitar's low E is 82 Hz, a voice can go lower still.
inline PitchConfig pitch_config(std::string_view kind, std::uint32_t sr) {
    if (kind == "harmonica") return {.sample_rate = sr};
    const float lo = kind == "melodic" ? 50.0f : 65.0f;
    PitchConfig cfg{.sample_rate = sr, .hpf_hz = lo * 0.8f, .band_lo_hz = lo};
    // One voice can't ring into itself, and on sung notes the check for that does slight harm.
    // Its octave errors are uncertain frames: on 40 real clips 0.9 halves them and loses no notes.
    if (kind == "voice") cfg.min_confidence = 0.9f, cfg.timbre = true;
    else cfg.overlapping = true;
    return cfg;
}

// Band edges for the colour of the sound, which is what changes from one sung syllable to the next.
inline constexpr std::array<float, 13> kBandEdgesHz{60, 200, 400, 630, 920, 1270, 1720, 2320, 3150, 4400, 6400, 9500, 14000};
using BandLevels = std::array<float, kBandEdgesHz.size() - 1>;

struct PitchFrame {
    std::uint64_t sample_index;  // centre of the analysis frame
    float rms_db;                // band-passed frame RMS, dBFS
    bool pitched;
    float freq_hz;               // 0 when unpitched
    float midi_float;            // 69 + 12 log2(f / A4); 0 when unpitched
    float confidence;            // YIN periodicity, 0..1
    BandLevels bands_db;         // around the frame's centre, before the band-pass; 0 without cfg.timbre
};

class PitchTracker {
public:
    explicit PitchTracker(PitchConfig cfg = {});
    ~PitchTracker();
    PitchTracker(const PitchTracker&) = delete;
    PitchTracker& operator=(const PitchTracker&) = delete;

    // Consumes exactly hop_size samples. Emits the frame one hop back (the centre
    // of the 3-frame median); returns false for the first call.
    bool process(const float* hop, PitchFrame& out) noexcept;

    const PitchConfig& config() const noexcept { return cfg_; }

private:
    int sounding_multiple(float hz) noexcept;
    void band_levels(const float* hop, BandLevels& out) noexcept;

    struct Impl;
    PitchConfig cfg_;
    std::unique_ptr<Impl> impl_;
};

}  // namespace f0craft::dsp
