#include "dsp/chord_tracker.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <numbers>

using namespace f0craft::dsp;

constexpr int SR = 48000;

// Notes with six overtones each, struck together and dying away.
static void add(std::vector<float>& x, double at, double dur, std::vector<int> notes) {
    x.resize(std::max(x.size(), std::size_t((at + dur) * SR)));
    for (int n : notes) {
        const double f = 440 * std::exp2((n - 69) / 12.0);
        for (int i = 0; i < int(dur * SR); ++i) {
            const double t = double(i) / SR, env = std::min(1.0, t / 0.005) * std::exp(-1.5 * t) * std::min(1.0, (dur - t) / 0.02);
            double y = 0, a = 1;
            for (int h = 1; h <= 6; ++h, a *= 0.7) y += a * std::sin(2 * std::numbers::pi * f * h * t);
            x[std::size_t(at * SR) + std::size_t(i)] += float(0.05 * env * y);
        }
    }
}

int main() {
    assert(chord_symbol(kNoChord) == "N" && chord_symbol(4 * 12 + 9) == "Am7" && chord_root(13) == "C#");

    std::vector<float> x;
    add(x, 0.5, 1.5, {45, 52, 57, 60, 64});      // Am
    add(x, 2.0, 1.5, {43, 47, 50, 55, 59, 65});  // G7
    add(x, 3.5, 1.5, {48, 52, 55, 59, 64});      // Cmaj7
    add(x, 5.5, 1.5, {64, 67, 72});              // C over its third, after a silence
    add(x, 7.5, 1.5, {60});                      // one note is no chord
    x.resize(x.size() + SR / 2);

    ChordTracker tracker;
    LiveChord live;
    std::vector<ChordFrame> frames;
    std::vector<std::string> said;
    ChordFrame f;
    for (float s : x)
        if (tracker.process(s, f)) {
            float sum = 0;
            for (float p : f.p) sum += p;
            assert(std::abs(sum - 1) < 1e-3f);
            frames.push_back(f);
            live.push(f);
            if (const auto c = chord_symbol(live.chord()); said.empty() || said.back() != c) said.push_back(c);
            assert(live.alternative() >= 0 && live.alternative() != live.chord());
        }
    assert(frames.front().p[kNoChord] == 1);  // silence

    const auto spans = chord_spans(frames);
    const char* want[] = {"Am", "G7", "Cmaj7", "C"};
    const double at[] = {0.5, 2.0, 3.5, 5.5};
    for (const auto& s : spans) std::printf("%s %.2f-%.2f (%.2f)\n", chord_symbol(s.chord).c_str(), double(s.start) / SR, double(s.end) / SR, s.confidence);
    assert(spans.size() == 4);
    for (int i = 0; i < 4; ++i) {
        assert(chord_symbol(spans[std::size_t(i)].chord) == want[i]);
        assert(std::abs(double(spans[std::size_t(i)].start) / SR - at[i]) < 0.1);
        assert(spans[std::size_t(i)].confidence > 0.5f && spans[std::size_t(i)].alternative != spans[std::size_t(i)].chord);
    }
    assert(said.back() == "N");
    for (const char* w : want) assert(std::find(said.begin(), said.end(), w) != said.end());
    assert(chord_spans({}).empty());
    std::puts("chord_tracker_test: ok");
}
