// A note struck while a quieter one rings on must read as itself, not as the low pitch they share.
#include "dsp/pitch_tracker.hpp"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <string_view>
#include <vector>

using namespace f0craft::dsp;

constexpr int SR = 48000;

// Share of a second of `note`, over `ringing` at 40 % of its level (0: nothing), that reads as it.
static double right(std::string_view kind, int note, int ringing = 0) {
    PitchTracker tracker(pitch_config(kind, SR));
    std::vector<float> hop(tracker.config().hop_size);
    int n = 0, good = 0;
    for (int i = 0; i + int(hop.size()) <= SR;) {
        for (auto& v : hop) {
            double y = 0;
            for (int p : {note, ringing}) {
                double a = p == note ? 0.05 : p ? 0.02 : 0.0;
                for (int h = 1; h <= 6; ++h, a *= 0.6)
                    y += a * std::sin(2 * std::numbers::pi * 440 * std::exp2((p - 69) / 12.0) * h * i / SR);
            }
            v = float(y);
            ++i;
        }
        PitchFrame f;
        if (!tracker.process(hop.data(), f) || i < SR / 5) continue;  // let the frame fill
        ++n;
        good += f.pitched && std::abs(f.midi_float - float(note)) < 0.25f;
    }
    return double(good) / n;
}

int main() {
    for (const char* kind : {"guitar", "melodic", "voice"})
        for (int note : {45, 52, 60, 69, 76}) assert(right(kind, note) > 0.99);
    for (const char* kind : {"guitar", "melodic"}) {
        assert(right(kind, 60, 55) > 0.95);  // C4 over G3: they share 65 Hz, C2
        assert(right(kind, 62, 55) > 0.95);  // a fifth: 98 Hz, G2
        assert(right(kind, 64, 60) > 0.95);  // a major third: 65 Hz, C2
        assert(right(kind, 55, 60) > 0.95);  // and downwards
    }
    std::puts("pitch_tracker_test OK");
}
