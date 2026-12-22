// A phrase played into the microphone of an empty MIDI track is written down: its notes within 50 ms, each
// with its confidence, source, algorithm and cents.
#include "recorder.hpp"

#include <cassert>
#include <cmath>
#include <cstdio>

using namespace f0craft;

int main() {
    const double rate = 48000;
    struct Played { int pitch; double cents, from, to; };
    const std::vector<Played> phrase{{60, 0, 0.30, 0.80}, {64, 20, 1.00, 1.40}, {67, -15, 1.60, 2.30}, {72, 0, 2.50, 3.00}};
    std::vector<float> x(std::size_t(3.4 * rate));
    double phase = 0;
    for (const auto& p : phrase) {
        const double hz = 440 * std::pow(2.0, (p.pitch + p.cents / 100 - 69) / 12);
        for (auto i = std::size_t(p.from * rate); i < std::size_t(p.to * rate); ++i) {
            const double t = double(i) / rate - p.from, env = std::min({1.0, t / 0.01, (p.to - p.from - t) / 0.02});
            phase += 2 * M_PI * hz / rate;
            x[i] = float(0.3 * env * (std::sin(phase) + 0.5 * std::sin(2 * phase) + 0.25 * std::sin(3 * phase)));
        }
    }
    const auto t = desk::listen(x.data(), x.size(), rate);
    for (const auto& n : t.notes) std::printf("%d %+.0f %.3f %.3f %.2f\n", n.pitch_midi, n.cents_offset, n.start_sec, n.duration_sec, n.confidence);
    assert(t.notes.size() == phrase.size());
    assert(t.algorithm && !t.algorithm->empty());
    for (std::size_t i = 0; i < phrase.size(); ++i) {
        const auto& n = t.notes[i];
        const auto& p = phrase[i];
        assert(n.pitch_midi == p.pitch);
        assert(std::abs(n.start_sec - p.from) < 0.05);
        assert(std::abs(n.start_sec + n.duration_sec - p.to) < 0.05);
        assert(std::abs(n.cents_offset - p.cents) < 5);
        assert(n.confidence > 0.5 && n.confidence <= 1);
        assert(!n.source.empty());
        assert(n.pitch_contour && !n.pitch_contour->empty());
    }
    std::puts("listen_test: ok");
}
