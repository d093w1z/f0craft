// The sound of a jam made while it plays: the right place in the song, the right pitch, at any
// speed, round a loop, and from the middle.
#include "audio/jam_stream.hpp"

#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <numbers>

using namespace f0craft::audio;

constexpr int kSr = 48000;

static std::vector<JamStream::Frame> play(JamStream& s, std::size_t n) {
    std::vector<JamStream::Frame> out(n);
    for (std::size_t k = 0; k < n; ++k)
        while (!s.read(k, out[k])) std::this_thread::sleep_for(std::chrono::microseconds(200));
    return out;
}

int main() {
    // Three minutes of 440 Hz, with a burst of 3 kHz for 20 ms every second.
    auto song = std::make_shared<std::vector<float>>(2 * 180 * kSr);
    for (int i = 0; i < 180 * kSr; ++i) {
        const double t = double(i) / kSr, in = std::fmod(t, 1.0);
        const bool burst = in < 0.02;
        (*song)[2 * i] = float(0.2 * std::sin(2 * std::numbers::pi * 440 * t));
        (*song)[2 * i + 1] = burst ? float(0.6 * std::sin(2 * std::numbers::pi * 3000 * t)) : 0.0f;
    }
    double worst = 0;  // ms
    const auto bursts = [&](const std::vector<JamStream::Frame>& x, double first, double every, std::size_t count) {
        std::vector<double> at;
        for (std::size_t i = 0; i < x.size(); ++i)
            if (std::abs(x[i].r) > 0.2f) at.push_back(double(i) / kSr), i += std::size_t(every * kSr / 2);
        assert(at.size() == count);
        for (std::size_t k = 0; k < at.size(); ++k) {
            const double off = (at[k] - first - double(k) * every) * 1000;
            worst = std::max(worst, std::abs(off));
            assert(std::abs(off) < 15);
        }
    };
    for (const double rate : {0.5, 0.75, 1.0, 1.25}) {
        const int bars = rate == 0.75 ? 169 : 20;  // the whole song once
        const auto all = std::uint64_t(180 / rate * kSr);
        const auto asked = std::chrono::steady_clock::now();
        // From 10.5 s of the song to its end: late in a long song the bursts are still in their places.
        JamStream s({.recording = song, .loop_start = 0, .loop_end = all, .from = std::uint64_t(10.5 / rate * kSr), .rate = rate}, kSr);
        while (!s.ready()) std::this_thread::sleep_for(std::chrono::microseconds(200));
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - asked).count();
        const auto x = play(s, std::size_t(bars / rate * kSr));
        bursts(x, 0.5 / rate, 1 / rate, std::size_t(bars));
        int up = 0;
        for (std::size_t i = kSr; i < std::size_t(11 * kSr); ++i) up += x[i - 1].l < 0 && x[i].l >= 0;
        assert(std::abs(up - 4400) <= 2);  // the pitch is kept
        // Two seconds of it, round and round, beginning in the middle.
        const auto a = std::uint64_t(20.5 / rate * kSr), b = std::uint64_t(22.5 / rate * kSr);
        JamStream l({.recording = song, .loop_start = a, .loop_end = b, .loop = true, .from = (b - a) / 2, .rate = rate}, kSr);
        bursts(play(l, std::size_t(20 / rate * kSr)), 0.5 / rate, 1 / rate, 20);
        std::printf("%.2fx: ready after %.1f ms, bursts within %.1f ms\n", rate, ms, worst);
    }

    // Notes: each in its place and at its pitch, the same from the middle as from the beginning, and never too loud.
    std::vector<SynthNote> notes;
    for (int i = 0; i < 400; ++i) notes.push_back({48.0 + (i * 7) % 36, 0.05 + 0.1 * (i / 2), 0.4, 60 + i % 60});
    Synth whole(notes, kSr);
    std::vector<float> x(2 * 20 * kSr), y(2 * kSr);
    whole.add(0, 20 * kSr, x.data(), 2);
    Synth part(notes, kSr);
    for (int at = 0; at < kSr; at += 100) part.add(std::uint64_t(5 * kSr + at), 100, &y[std::size_t(2 * at)], 2);
    float peak = 0;
    for (float v : x) peak = std::max(peak, std::abs(v));
    for (std::size_t i = 0; i < y.size(); ++i) assert(std::abs(y[i] - x[i + 2 * 5 * kSr]) < 1e-4f);
    std::printf("peak of eight notes at a time %.2f\n", peak);
    assert(peak > 0.25f && peak < 0.9f && x[2 * 2399] == 0 && x[2 * 2440] != 0);
    std::puts("ok");
}
