#include "dsp/pitch_tracker.hpp"

#include <aubio/aubio.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <vector>

namespace f0craft::dsp {
namespace {

// RBJ-cookbook 2nd-order Butterworth section, transposed direct form II.
struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;

    static Biquad make(bool highpass, double fc, double fs) {
        const double w = 2 * std::numbers::pi * fc / fs, c = std::cos(w), alpha = std::sin(w) / std::numbers::sqrt2;  // Q = 1/sqrt2
        const double a0 = 1 + alpha;
        Biquad q;
        q.b0 = (highpass ? (1 + c) : (1 - c)) / 2 / a0;
        q.b1 = (highpass ? -(1 + c) : (1 - c)) / a0;
        q.b2 = q.b0;
        q.a1 = -2 * c / a0;
        q.a2 = (1 - alpha) / a0;
        return q;
    }
    double operator()(double x) noexcept {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

// sounding_multiple(): how many multiples of the pitch are tried, with how many harmonics each.
constexpr int kMultiples = 8, kHarmonics = 8;
constexpr float kHighestMultipleHz = 1400.0f;
constexpr float kPresent = 0.35f;     // a pitch this strong next to its loudest harmonic is really there
constexpr float kAsHeardBias = 1.4f;  // the pitch as YIN heard it must be beaten by this much

constexpr std::uint32_t kTimbreFrame = 1024;

// How far before a frame's end its pitch belongs: YIN hears the newest half best. Measured with
// wobbling tones from 110 to 880 Hz, where it is right within 3 ms.
constexpr std::uint32_t kLabel = 640;

struct Raw {
    std::uint64_t centre;
    float rms_db, confidence, midi;
    bool pitched;
};

}  // namespace

struct PitchTracker::Impl {
    aubio_pitch_t* pitch = nullptr;
    fvec_t* in = nullptr;  // the last frame of band-passed input, newest first
    fvec_t* out = nullptr;
    // 80 Hz HPF, then the band-pass as HP(180) + LP(3800): 4th order overall.
    Biquad dc, hp, lp;
    std::array<double, 64> hop_energy{};
    std::size_t hops_per_frame = 0, e_head = 0;
    double energy = 0;
    std::uint64_t samples = 0;
    std::array<Raw, 3> raw{};
    std::size_t n_raw = 0;
    std::vector<float> window;  // Hann, frame_size
    std::vector<float> unfiltered, timbre_window;  // the last frame and a hop of input, oldest first; Hann
    aubio_fft_t* fft = nullptr;
    fvec_t* fft_in = nullptr;
    cvec_t* spectrum = nullptr;
    // Octave guard state for the current note (reset by an unpitched frame).
    bool in_note = false;
    float note_peak_db = 0, last_midi = 0;

    ~Impl() {
        if (fft) del_aubio_fft(fft);
        if (fft_in) del_fvec(fft_in);
        if (spectrum) del_cvec(spectrum);
        if (pitch) del_aubio_pitch(pitch);
        if (in) del_fvec(in);
        if (out) del_fvec(out);
    }
};

PitchTracker::PitchTracker(PitchConfig cfg) : cfg_(cfg), impl_(std::make_unique<Impl>()) {
    auto& m = *impl_;
    m.hops_per_frame = cfg.frame_size / cfg.hop_size;
    if (cfg.frame_size % cfg.hop_size || m.hops_per_frame > m.hop_energy.size())
        throw std::invalid_argument("frame_size must be a multiple of hop_size, at most 64 hops");
    m.pitch = new_aubio_pitch(cfg.method, cfg.frame_size, cfg.frame_size, cfg.sample_rate);
    m.in = new_fvec(cfg.frame_size);
    m.out = new_fvec(1);
    if (!m.pitch || !m.in || !m.out) throw std::runtime_error("aubio pitch setup failed");
    aubio_pitch_set_unit(m.pitch, "Hz");
    aubio_pitch_set_silence(m.pitch, -120.0f);  // gating is ours, after the band-pass
    if (cfg.overlapping) {
        m.window.resize(cfg.frame_size);
        for (std::uint32_t i = 0; i < cfg.frame_size; ++i)
            m.window[i] = float(0.5 - 0.5 * std::cos(2 * std::numbers::pi * i / cfg.frame_size));
    }
    if (cfg.timbre) {
        if (cfg.frame_size < kTimbreFrame) throw std::invalid_argument("timbre needs frame_size >= 1024");
        m.unfiltered.assign(cfg.frame_size + cfg.hop_size, 0.0f);
        m.timbre_window.resize(kTimbreFrame);
        for (std::uint32_t i = 0; i < kTimbreFrame; ++i)
            m.timbre_window[i] = float(0.5 - 0.5 * std::cos(2 * std::numbers::pi * i / kTimbreFrame));
        m.fft = new_aubio_fft(kTimbreFrame);
        m.fft_in = new_fvec(kTimbreFrame);
        m.spectrum = new_cvec(kTimbreFrame);
        if (!m.fft || !m.fft_in || !m.spectrum) throw std::runtime_error("aubio FFT setup failed");
    }
    m.dc = Biquad::make(true, cfg.hpf_hz, cfg.sample_rate);
    m.hp = Biquad::make(true, cfg.band_lo_hz, cfg.sample_rate);
    m.lp = Biquad::make(false, cfg.band_hi_hz, cfg.sample_rate);
}

PitchTracker::~PitchTracker() = default;

// Two notes sounding together repeat at a common, longer period (G3 over C4: C2), and YIN reports
// that. Little or nothing sounds at the low pitch itself; then, of its multiples, this picks the one whose
// harmonics carry the most energy, weighted as in Klapuri's summed-harmonics salience.
int PitchTracker::sounding_multiple(float hz) noexcept {
    const auto& m = *impl_;
    std::array<float, kMultiples * kHarmonics + 1> amp{};
    for (std::size_t q = 1; q < amp.size() && hz * float(q) <= cfg_.band_hi_hz; ++q) {  // Goertzel
        const double c = 2 * std::cos(2 * std::numbers::pi * hz * double(q) / cfg_.sample_rate);
        double s1 = 0, s2 = 0;
        for (std::size_t i = 0; i < m.window.size(); ++i) {
            const double s = double(m.in->data[i] * m.window[i]) + c * s1 - s2;
            s2 = s1;
            s1 = s;
        }
        amp[q] = float(std::sqrt(std::max(0.0, s1 * s1 + s2 * s2 - c * s1 * s2)));
    }
    if (amp[1] > kPresent * *std::max_element(amp.begin(), amp.end())) return 1;
    int best = 1;
    float best_salience = 0;
    for (int k = 1; k <= kMultiples && (k == 1 || hz * float(k) <= kHighestMultipleHz); ++k) {
        const float f = hz * float(k);
        float salience = 0;
        for (int h = 1; h <= kHarmonics; ++h) salience += (f + 27.0f) / (f * float(h) + 320.0f) * amp[std::size_t(k * h)];
        if (k == 1) salience *= kAsHeardBias;
        if (salience > best_salience) best_salience = salience, best = k;
    }
    return best;
}

void PitchTracker::band_levels(const float* hop, BandLevels& out) noexcept {
    auto& m = *impl_;
    std::copy(m.unfiltered.begin() + cfg_.hop_size, m.unfiltered.end(), m.unfiltered.begin());
    std::copy_n(hop, cfg_.hop_size, m.unfiltered.end() - cfg_.hop_size);
    const float* at = m.unfiltered.data() + cfg_.frame_size - kLabel - kTimbreFrame / 2;  // the emitted frame is one hop back
    for (std::uint32_t i = 0; i < kTimbreFrame; ++i) m.fft_in->data[i] = at[i] * m.timbre_window[i];
    aubio_fft_do(m.fft, m.fft_in, m.spectrum);
    auto bin = [&](float hz) { return std::min(m.spectrum->length, uint_t(std::ceil(hz * kTimbreFrame / float(cfg_.sample_rate)))); };
    for (std::size_t b = 0; b < out.size(); ++b) {
        double power = 0;
        for (uint_t k = bin(kBandEdgesHz[b]); k < bin(kBandEdgesHz[b + 1]); ++k) power += double(m.spectrum->norm[k]) * m.spectrum->norm[k];
        out[b] = float(10 * std::log10(8 * power / (double(kTimbreFrame) * kTimbreFrame) + 1e-9));
    }
}

bool PitchTracker::process(const float* hop, PitchFrame& frame) noexcept {
    auto& m = *impl_;
    BandLevels bands{};
    if (cfg_.timbre) band_levels(hop, bands);
    // YIN compares the first half of a frame with what follows it. Given the frame backwards, newest
    // sample first, it finds the same period, and a new note is heard once it fills the newest half.
    std::copy_backward(m.in->data, m.in->data + cfg_.frame_size - cfg_.hop_size, m.in->data + cfg_.frame_size);
    double e = 0;
    for (std::uint32_t i = 0; i < cfg_.hop_size; ++i) {
        const double y = m.lp(m.hp(m.dc(hop[i])));
        m.in->data[cfg_.hop_size - 1 - i] = static_cast<smpl_t>(y);
        e += y * y;
    }
    m.energy += e - m.hop_energy[m.e_head];
    m.hop_energy[m.e_head] = e;
    m.e_head = (m.e_head + 1) % m.hops_per_frame;
    m.samples += cfg_.hop_size;

    aubio_pitch_do(m.pitch, m.in, m.out);
    float hz = m.out->data[0];
    const float conf = aubio_pitch_get_confidence(m.pitch);
    const float rms_db = 10.0f * std::log10(float(std::max(m.energy, 1e-20) / cfg_.frame_size));
    const bool pitched = rms_db >= cfg_.gate_dbfs && conf >= cfg_.min_confidence && hz > 0.0f;

    if (cfg_.overlapping && pitched) hz *= float(sounding_multiple(hz));

    // Shift the 3-frame window.
    m.raw[0] = m.raw[1];
    m.raw[1] = m.raw[2];
    m.raw[2] = {m.samples > kLabel ? m.samples - kLabel : 0, rms_db, conf,
                pitched ? 69.0f + 12.0f * std::log2(hz / cfg_.tuning_a4_hz) : 0.0f, pitched};
    if (++m.n_raw < 2) return false;

    // Median removes a one-frame octave glitch; it needs both neighbours to vote.
    const Raw& c = m.raw[1];
    float midi = c.midi;
    if (c.pitched && m.n_raw >= 3 && m.raw[0].pitched && m.raw[2].pitched) {
        float v[3] = {m.raw[0].midi, c.midi, m.raw[2].midi};
        std::sort(v, v + 3);
        midi = v[1];
    }

    // Octave guard: a note's release tail is dominated by H2 (measured on a real harp:
    // 17-23 dB above H1), so YIN reads it an octave up. Within a note, a jump of a whole
    // number of octaves while the level is well below the note's peak is folded back; a
    // deliberate octave leap at playing level passes.
    if (!c.pitched) {
        m.in_note = false;
    } else if (!m.in_note) {
        m.in_note = true;
        m.note_peak_db = c.rms_db;
        m.last_midi = midi;
    } else {
        m.note_peak_db = std::max(m.note_peak_db, c.rms_db);
        const float d = midi - m.last_midi, octaves = std::round(d / 12.0f);
        if (octaves != 0.0f && std::abs(d - 12.0f * octaves) <= 0.5f && c.rms_db < m.note_peak_db - cfg_.octave_guard_db)
            midi -= 12.0f * octaves;
        m.last_midi = midi;
    }
    frame = {c.centre, c.rms_db, c.pitched, c.pitched ? cfg_.tuning_a4_hz * std::exp2((midi - 69.0f) / 12.0f) : 0.0f,
             c.pitched ? midi : 0.0f, c.confidence, bands};
    return true;
}

}  // namespace f0craft::dsp
