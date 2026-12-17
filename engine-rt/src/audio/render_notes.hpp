// Notes played by a plain synth, as core/render.py does it: a few harmonics under a quick attack and
// a gentle decay, for songs without a recording. Not for the audio thread.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

namespace f0craft::audio {

struct SynthNote { double midi, start_sec, duration_sec; int velocity; };  // midi: with its cents; times as played

// Interleaved stereo, the same on both sides, peak 0.5. At least `min_frames` long.
inline std::vector<float> render_notes(const std::vector<SynthNote>& notes, std::uint32_t sr, std::size_t min_frames = 0) {
    constexpr std::array kPartials{1.0, 0.45, 0.25, 0.12, 0.06};
    constexpr double kAttack = 0.008, kRelease = 0.08, kTail = 0.5;
    double end = 0;
    for (const auto& n : notes) end = std::max(end, n.start_sec + n.duration_sec);
    const auto frames = std::max(min_frames, std::size_t((end + kTail) * sr) + 1);
    std::vector<float> mono(frames);
    for (const auto& n : notes) {
        const double f0 = 440.0 * std::exp2((n.midi - 69) / 12), dur = std::max(n.duration_sec, 0.05);
        const auto at = std::size_t(n.start_sec * sr), len = std::min(std::size_t((dur + kRelease) * sr), frames - std::min(at, frames));
        // Each partial is a resonator, y[i] = 2 cos(w) y[i-1] - y[i-2]: no sine per sample.
        std::array<double, kPartials.size()> a{}, b{}, c{};
        std::size_t partials = 0;
        for (; partials < kPartials.size() && f0 * double(partials + 1) < sr / 2.0; ++partials) {
            const double w = 2 * std::numbers::pi * f0 * double(partials + 1) / sr;
            a[partials] = 0, b[partials] = -kPartials[partials] * std::sin(w), c[partials] = 2 * std::cos(w);
        }
        const double loud = 0.35 + 0.65 * n.velocity / 127.0, decay = std::exp(-1.2 / sr);
        double fade = loud;
        for (std::size_t i = 0; i < len; ++i, fade *= decay) {
            const double t = double(i) / sr;
            double y = 0;
            for (std::size_t k = 0; k < partials; ++k) {
                y += a[k];
                const double next = c[k] * a[k] - b[k];
                b[k] = a[k], a[k] = next;
            }
            mono[at + i] += float(y * fade * std::min(1.0, t / kAttack) * std::clamp((dur + kRelease - t) / kRelease, 0.0, 1.0));
        }
    }
    float peak = 0;
    for (float x : mono) peak = std::max(peak, std::abs(x));
    std::vector<float> out(frames * 2);
    if (peak > 0)
        for (std::size_t i = 0; i < frames; ++i) out[2 * i] = out[2 * i + 1] = mono[i] * (0.5f / peak);
    return out;
}

}  // namespace f0craft::audio
