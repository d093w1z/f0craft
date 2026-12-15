#include "dsp/chord_tracker.hpp"

#include <aubio/aubio.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <numbers>
#include <stdexcept>

namespace f0craft::dsp {
namespace {

constexpr const char* kRoots[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

constexpr int kLow = 36, kHigh = 88;          // notes looked for: C2..E6
constexpr int kNotes = kHigh - kLow + 1;
constexpr int kHarmonics = 12;
constexpr float kHarmonicDecay = 0.8f;       // each overtone against the one below
constexpr float kSpreadCents = 20.0f;         // tolerance for tuning and stiff strings
constexpr float kTopHz = 4000.0f;
constexpr int kIterations = 25;
constexpr int kFloorBins = 64;
constexpr float kFloor = 2.0f;
constexpr int kBassTop = 50;                  // notes up to D3 are the bass: they count less
constexpr float kBassShare = 1.0f;
constexpr float kFaint = 0.005f;               // notes this far below the loudest are ignored
constexpr float kCompress = 0.5f;             // loud notes don't drown the third
constexpr float kBassBonus = 0.08f;           // the lowest note is usually the root
constexpr float kPlainBonus = 0.02f;          // major and minor are the common reading
constexpr float kSharpness = 28.0f;
constexpr float kChordLean = 2.0f;            // log-odds; a missed chord is worse than a melody read as one
constexpr float kChangeCost = 10.0f;           // log-probability a change of chord has to win back

}  // namespace

std::string chord_root(int chord) { return kRoots[chord % 12]; }
std::string chord_symbol(int chord) {
    return chord == kNoChord ? "N" : kRoots[chord % 12] + std::string(kChordQualities[std::size_t(chord / 12)].suffix);
}

struct ChordTracker::Impl {
    ChordConfig cfg;
    aubio_fft_t* fft = nullptr;
    fvec_t* in = nullptr;
    cvec_t* spec = nullptr;
    std::array<float, kFrame> ring{}, window{};
    std::uint64_t samples = 0;
    int bins = 0;                     // spectrum bins used, up to kTopHz
    std::vector<float> atoms;         // kNotes rows of `bins`, each summing to 1
    std::vector<float> v, fit;
    std::array<float, kNotes> act{};
    std::array<float, 12> chroma{};
    std::array<std::array<float, 12>, kChords> shape{};

    explicit Impl(ChordConfig c) : cfg(c) {
        fft = new_aubio_fft(kFrame);
        in = new_fvec(kFrame);
        spec = new_cvec(kFrame);
        if (!fft || !in || !spec) throw std::runtime_error("cannot set up the chord FFT");
        for (std::uint32_t i = 0; i < kFrame; ++i)
            window[i] = float(0.5 - 0.5 * std::cos(2 * std::numbers::pi * i / kFrame));
        const float bin_hz = float(cfg.sample_rate) / kFrame;
        bins = int(kTopHz / bin_hz);
        v.assign(std::size_t(bins), 0), fit.assign(std::size_t(bins), 0);
        atoms.assign(std::size_t(kNotes * bins), 0);
        for (int n = 0; n < kNotes; ++n) {
            float* a = &atoms[std::size_t(n * bins)];
            const float f0 = cfg.tuning_a4_hz * std::exp2(float(kLow + n - 69) / 12.0f);
            float w = 1;
            for (int h = 1; h <= kHarmonics && f0 * float(h) < kTopHz; ++h, w *= kHarmonicDecay) {
                // The Hann window's main lobe (about a Gaussian), widened by the tolerance.
                const float f = f0 * float(h), lobe = 0.72f * bin_hz;
                const float tol = f * (std::exp2(kSpreadCents / 1200.0f) - 1), sigma = std::sqrt(lobe * lobe + tol * tol / 4);
                for (int b = std::max(1, int((f - 5 * sigma) / bin_hz)); b < bins && float(b) * bin_hz < f + 5 * sigma; ++b) {
                    const float d = (float(b) * bin_hz - f) / sigma;
                    a[b] += w * std::exp(-0.5f * d * d) * lobe / sigma;
                }
            }
            float sum = 0;
            for (int b = 0; b < bins; ++b) sum += a[b];
            for (int b = 0; b < bins; ++b) a[b] /= sum;
        }
        for (int q = 0; q < int(kChordQualities.size()); ++q)
            for (int r = 0; r < 12; ++r) {
                auto& s = shape[std::size_t(q * 12 + r)];
                float norm = 0;
                for (int t : kChordQualities[std::size_t(q)].tones)
                    if (t >= 0) s[std::size_t((r + t) % 12)] = 1, norm += 1;
                for (auto& x : s) x /= std::sqrt(norm);
            }
    }
    ~Impl() {
        if (fft) del_aubio_fft(fft);
        if (in) del_fvec(in);
        if (spec) del_cvec(spec);
    }

    void frame(ChordFrame& out) noexcept {
        double energy = 0;
        for (std::uint32_t i = 0; i < kFrame; ++i) {
            const float x = ring[(samples + i) % kFrame];
            energy += double(x) * x;
            in->data[i] = x * window[i];
        }
        out.sample_index = samples > kFrame / 2 ? samples - kFrame / 2 : 0;
        out.rms_db = float(10 * std::log10(energy / kFrame + 1e-12));
        out.p.fill(0);
        chroma.fill(0);
        if (out.rms_db < cfg.gate_dbfs) {
            out.p[kNoChord] = 1;
            return;
        }
        aubio_fft_do(fft, in, spec);
        float total = 0;
        const int low_bin = int(60.0f * kFrame / float(cfg.sample_rate));  // rumble and mains hum
        // Between partials is noise: its local level, the median of each 64 bins (375 Hz), comes off.
        for (int at = 0; at < bins; at += kFloorBins) {
            const int n = std::min(kFloorBins, bins - at);
            std::array<float, kFloorBins> part;
            std::copy_n(spec->norm + at, n, part.begin());
            std::nth_element(part.begin(), part.begin() + n / 2, part.begin() + n);
            const float floor = kFloor * part[std::size_t(n / 2)];
            for (int b = at; b < at + n; ++b) total += v[std::size_t(b)] = b < low_bin ? 0 : std::max(0.0f, spec->norm[b] - floor);
        }
        if (total <= 0) {
            out.p[kNoChord] = 1;
            return;
        }
        // Multiplicative updates for the KL divergence; atoms sum to 1, so the denominator is 1.
        act.fill(total / kNotes);
        for (int it = 0; it < kIterations; ++it) {
            std::fill(fit.begin(), fit.end(), 1e-9f * total);
            for (int n = 0; n < kNotes; ++n) {
                const float g = act[std::size_t(n)], *a = &atoms[std::size_t(n * bins)];
                for (int b = 0; b < bins; ++b) fit[std::size_t(b)] += g * a[b];
            }
            for (int b = 0; b < bins; ++b) fit[std::size_t(b)] = v[std::size_t(b)] / fit[std::size_t(b)];
            for (int n = 0; n < kNotes; ++n) {
                const float* a = &atoms[std::size_t(n * bins)];
                float s = 0;
                for (int b = 0; b < bins; ++b) s += a[b] * fit[std::size_t(b)];
                act[std::size_t(n)] *= s;
            }
        }
        const float top = *std::max_element(act.begin(), act.end());
        int lowest = -1;
        for (int n = 0; n < kNotes; ++n) {
            const float g = act[std::size_t(n)] / top;
            if (lowest < 0 && g > 0.15f) lowest = n;
            auto& pc = chroma[std::size_t((kLow + n) % 12)];  // an octave doubling adds nothing
            if (g > kFaint) pc = std::max(pc, std::pow(g, kCompress) * (kLow + n <= kBassTop ? kBassShare : 1.0f));
        }
        float norm = 0;
        for (float x : chroma) norm += x * x;
        norm = std::sqrt(norm);
        std::array<float, kChordStates> score;
        std::array<float, kChords> plain;  // fit to each shape alone
        for (int c = 0; c < kChords; ++c) {
            float s = 0;
            for (int k = 0; k < 12; ++k) s += shape[std::size_t(c)][std::size_t(k)] * chroma[std::size_t(k)];
            plain[std::size_t(c)] = s / norm;
            score[std::size_t(c)] = s / norm + (c % 12 == (kLow + lowest) % 12 ? kBassBonus : 0) + (c < 24 ? kPlainBonus : 0);
        }
        // Is it a chord at all? A logistic model of the pitch classes' levels: a chord has three
        // that really sound and little besides; a melody note, even over the tail of the one
        // before it, has fewer, and noise has all twelve. Fitted on sampled guitars and pianos
        // against melodies and noise (experiments/08-chords), leaning towards a chord.
        auto level = chroma;
        std::sort(level.begin(), level.end(), std::greater<>());
        float rest = 0, fit_best = 0;
        for (int k = 4; k < 12; ++k) rest += level[std::size_t(k)] / 8;
        for (int c = 0; c < kChords; ++c) fit_best = std::max(fit_best, plain[std::size_t(c)]);
        const float odds = 2.7f * fit_best + (4.2f * level[1] + 5.1f * level[2] - 4.6f * level[3] - 9.5f * rest) / level[0]
                           - 4.5f + kChordLean;
        const float is_chord = 1 / (1 + std::exp(-odds));
        const float best = *std::max_element(score.begin(), score.end() - 1);
        float sum = 0;
        for (std::size_t c = 0; c < kChords; ++c) sum += out.p[c] = std::exp(kSharpness * (score[c] - best));
        for (std::size_t c = 0; c < kChords; ++c) out.p[c] *= is_chord / sum;
        out.p[kNoChord] = 1 - is_chord;
        const float peak = *std::max_element(chroma.begin(), chroma.end());
        for (auto& x : chroma) x /= peak;
    }
};

ChordTracker::ChordTracker(ChordConfig cfg) : impl_(std::make_unique<Impl>(cfg)) {}
ChordTracker::~ChordTracker() = default;
const std::array<float, 12>& ChordTracker::chroma() const noexcept { return impl_->chroma; }

bool ChordTracker::process(float x, ChordFrame& out) noexcept {
    auto& m = *impl_;
    m.ring[m.samples % kFrame] = x;
    if (++m.samples % kHop) return false;
    m.frame(out);
    return true;
}

void LiveChord::push(const ChordFrame& f) noexcept {
    const float stay = *std::max_element(score_.begin(), score_.end()) - kChangeCost;
    for (std::size_t c = 0; c < score_.size(); ++c) {
        score_[c] = std::max(score_[c], stay) + std::log(f.p[c] + 1e-4f);
        smooth_[c] += 0.2f * (f.p[c] - smooth_[c]);
    }
    const auto top = std::max_element(score_.begin(), score_.end());
    best_ = int(top - score_.begin());
    const float m = *top;  // keep the sums small
    for (auto& s : score_) s -= m;
}

int LiveChord::alternative() const noexcept {
    int alt = -1;
    for (int c = 0; c < kChords; ++c)
        if (c != best_ && (alt < 0 || smooth_[std::size_t(c)] > smooth_[std::size_t(alt)])) alt = c;
    return alt;
}

std::vector<ChordSpan> chord_spans(std::span<const ChordFrame> frames) {
    std::vector<ChordSpan> out;
    if (frames.empty()) return out;
    std::array<float, kChordStates> score{};
    std::vector<std::array<std::uint8_t, kChordStates>> from(frames.size());
    static_assert(kChordStates <= 256);
    for (std::size_t i = 0; i < frames.size(); ++i) {
        const auto top = std::max_element(score.begin(), score.end());
        const auto best = std::uint8_t(top - score.begin());
        const float change = *top - kChangeCost, base = *top;
        for (std::size_t c = 0; c < score.size(); ++c) {
            const bool stay = score[c] >= change;
            from[i][c] = stay ? std::uint8_t(c) : best;
            score[c] = (stay ? score[c] : change) - base + std::log(frames[i].p[c] + 1e-4f);
        }
    }
    std::vector<int> path(frames.size());
    int c = int(std::max_element(score.begin(), score.end()) - score.begin());
    for (std::size_t i = frames.size(); i-- > 0;) path[i] = c, c = from[i][std::size_t(c)];

    constexpr auto half = ChordTracker::kHop / 2;
    for (std::size_t a = 0; a < frames.size();) {
        std::size_t b = a + 1;
        while (b < frames.size() && path[b] == path[a]) ++b;
        if (path[a] != kNoChord) {
            std::array<float, kChordStates> mean{};
            for (std::size_t i = a; i < b; ++i)
                for (std::size_t k = 0; k < mean.size(); ++k) mean[k] += frames[i].p[k] / float(b - a);
            int alt = -1;
            for (int k = 0; k < kChords; ++k)
                if (k != path[a] && (alt < 0 || mean[std::size_t(k)] > mean[std::size_t(alt)])) alt = k;
            const auto s = frames[a].sample_index;
            out.push_back({s > half ? s - half : 0, frames[b - 1].sample_index + half, path[a], alt,
                           mean[std::size_t(path[a])], mean[std::size_t(alt)]});
        }
        a = b;
    }
    return out;
}

}  // namespace f0craft::dsp
