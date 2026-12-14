// Latency detector on simulated loopbacks with a known delay: noise, gain, a loud
// reflection, a speaker/mic low-pass, and a polarity flip. Gate tolerance is ±5 ms; the
// detector should land within a few samples.
#include "audio/latency_detect.hpp"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numbers>
#include <random>
#include <vector>

using f0craft::audio::detect_burst;

constexpr double kSr = 48000, kTone = 1000;
constexpr std::size_t kBurst = 480, kWindow = 24000;  // 10 ms burst, 500 ms capture
constexpr long kGateSamples = 240;                    // ±5 ms

std::vector<float> make_burst() {
    std::vector<float> b(kBurst);
    for (std::size_t i = 0; i < kBurst; ++i)
        b[i] = float(0.5 * (0.5 - 0.5 * std::cos(2 * std::numbers::pi * i / (kBurst - 1))) *
                     std::sin(2 * std::numbers::pi * kTone * i / kSr));
    return b;
}

struct Path {
    std::size_t delay;
    double gain = 0.3, noise = 0.003;
    double echo_gain = 0, echo_ms = 0;  // reflection after the direct path
    double lowpass_hz = 0;              // one-pole speaker/mic roll-off
    double polarity = 1;
};

std::vector<float> simulate(const std::vector<float>& b, const Path& p, unsigned seed) {
    std::vector<double> y(kWindow, 0.0);
    auto add = [&](std::size_t at, double g) {
        for (std::size_t i = 0; i < kBurst && at + i < kWindow; ++i) y[at + i] += g * b[i];
    };
    add(p.delay, p.polarity * p.gain);
    if (p.echo_gain > 0) add(p.delay + std::size_t(p.echo_ms * kSr / 1000), p.polarity * p.gain * p.echo_gain);
    if (p.lowpass_hz > 0) {
        const double a = std::exp(-2 * std::numbers::pi * p.lowpass_hz / kSr);
        double s = 0;
        for (auto& v : y) v = s = (1 - a) * v + a * s;
    }
    std::mt19937 rng(seed);
    std::normal_distribution<double> n(0, p.noise);
    std::vector<float> out(kWindow);
    for (std::size_t i = 0; i < kWindow; ++i) out[i] = float(y[i] + n(rng) + 0.01);  // + DC offset
    return out;
}

int main() {
    const auto b = make_burst();
    int fails = 0;
    auto check = [&](const char* what, const Path& p, long tolerance) {
        for (unsigned seed = 1; seed <= 3; ++seed) {
            const auto cap = simulate(b, p, seed);
            const auto d = detect_burst(cap.data(), cap.size(), b.data(), b.size(), kTone, kSr);
            const long err = d ? long(d->lag) - long(p.delay) : 99999;
            const bool ok = d && std::labs(err) <= tolerance;
            if (!ok || seed == 1)
                std::printf("%-28s delay %6zu  err %+6ld samples  snr %5.1f dB %s\n", what, p.delay, err,
                            d ? d->snr_db : 0.0, ok ? "" : "FAIL");
            fails += !ok;
        }
    };
    for (std::size_t delay : {96, 480, 2400, 7200, 14400})  // 2, 10, 50, 150, 300 ms
        check("clean", {.delay = delay}, 2);
    check("noisy (SNR ~0 dB per sample)", {.delay = 6000, .noise = 0.1}, 24);
    check("quiet (gain 0.02)", {.delay = 6000, .gain = 0.02}, 24);
    // A reflection closer than the burst length (10 ms) merges with the direct path into one
    // envelope peak; the error is bounded by the reflection delay. Only the gate (±5 ms) holds.
    check("reflection 1.4x at +4 ms", {.delay = 6000, .echo_gain = 1.4, .echo_ms = 4}, kGateSamples);
    check("reflection 0.8x at +12 ms", {.delay = 6000, .echo_gain = 0.8, .echo_ms = 12}, 4);
    check("speaker low-pass 1.5 kHz", {.delay = 6000, .lowpass_hz = 1500}, 12);
    check("polarity flipped", {.delay = 6000, .polarity = -1}, 2);

    // No loopback at all: must refuse rather than invent a latency.
    const auto silence = simulate(b, {.delay = 0, .gain = 0}, 7);
    const auto none = detect_burst(silence.data(), silence.size(), b.data(), b.size(), kTone, kSr);
    std::printf("%-28s %s\n", "no signal", none ? "FAIL (detected)" : "rejected");
    fails += none.has_value();

    std::printf(fails ? "FAILED %d\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
