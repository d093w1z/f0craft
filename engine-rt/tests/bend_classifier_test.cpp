#include "dsp/bend_classifier.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <vector>

using namespace f0craft::dsp;

static constexpr double kHop = 256.0 / 48000.0;

// Feeds p(t) for `sec` seconds; returns the states.
template <class F>
static std::vector<PitchState> run(BendClassifier& c, double sec, F p, double t0 = 0) {
    std::vector<PitchState> out;
    for (double t = t0; t < t0 + sec; t += kHop) out.push_back(c.push(p(t)));
    return out;
}

static double share(const std::vector<PitchState>& s, PitchState want, std::size_t skip) {
    std::size_t n = 0;
    for (std::size_t i = skip; i < s.size(); ++i) n += s[i] == want;
    return double(n) / double(s.size() - skip);
}

int main() {
    const std::size_t warm = std::size_t(0.25 / kHop);  // first full window
    {   // steady note with ±8 cents of noise-like wobble
        BendClassifier c;
        auto s = run(c, 1.0, [](double t) { return 72.0 + 0.08 * std::sin(2 * std::numbers::pi * 13 * t); });
        assert(share(s, PitchState::Stable, warm) == 1.0);
    }
    {   // 5.5 Hz vibrato, ±35 cents (0.70 st peak-to-peak)
        BendClassifier c;
        auto s = run(c, 1.5, [](double t) { return 74.0 + 0.35 * std::sin(2 * std::numbers::pi * 5.5 * t); });
        assert(share(s, PitchState::Vibrato, warm) > 0.9);
    }
    {   // rate band edges, 4.2 and 7.5 Hz, ±25 cents
        for (double f : {4.2, 7.5}) {
            BendClassifier c;
            auto s = run(c, 2.0, [f](double t) { return 74.0 + 0.25 * std::sin(2 * std::numbers::pi * f * t); });
            assert(share(s, PitchState::Vibrato, warm) > 0.8);
        }
    }
    {   // vibrato riding a 2 st/s slide (0.5 st per window) drifts too much to be vibrato
        BendClassifier c;
        auto s = run(c, 1.0, [](double t) { return 74.0 + 0.30 * std::sin(2 * std::numbers::pi * 6.0 * t) - 2.0 * t; });
        assert(share(s, PitchState::Vibrato, warm) < 0.1);
    }
    {   // narrow ±20 cent vibrato is vibrato, not stable (the two rules overlap)
        BendClassifier c;
        auto s = run(c, 1.5, [](double t) { return 74.0 + 0.20 * std::sin(2 * std::numbers::pi * 6.5 * t); });
        assert(share(s, PitchState::Vibrato, warm) > 0.9);
    }
    {   // too slow (2 Hz) and too narrow (±8 cents) are not vibrato
        BendClassifier a, b;
        auto s = run(a, 1.5, [](double t) { return 74.0 + 0.35 * std::sin(2 * std::numbers::pi * 2.0 * t); });
        assert(share(s, PitchState::Vibrato, warm) < 0.05);
        s = run(b, 1.5, [](double t) { return 74.0 + 0.08 * std::sin(2 * std::numbers::pi * 6.0 * t); });
        assert(share(s, PitchState::Vibrato, warm) == 0.0);
    }
    {   // 2-draw whole-step bend: 150 ms at G4, 100 ms glide down 2 st, hold
        BendClassifier c;
        auto p = [](double t) { return t < 0.15 ? 67.0 : t < 0.25 ? 67.0 - 2.0 * (t - 0.15) / 0.10 : 65.0; };
        auto s = run(c, 0.8, p);
        auto first = std::find(s.begin(), s.end(), PitchState::Bend);
        assert(first != s.end());
        // Once detected, the bend holds until the window is flat at the bent pitch: no transition gap.
        auto last = std::find_if(first, s.end(), [](auto st) { return st != PitchState::Bend; });
        assert(last != s.end() && *last == PitchState::Stable);
        assert(std::all_of(last, s.end(), [](auto st) { return st == PitchState::Stable; }));
        assert(c.direction() == 0);
    }
    {   // a scoop shorter than 120 ms is not an intentional bend
        BendClassifier c;
        auto p = [](double t) { return t < 0.15 ? 67.0 : t < 0.19 ? 66.0 : 67.0; };
        auto s = run(c, 0.6, p);
        for (auto st : s) assert(st != PitchState::Bend);
    }
    {   // abrupt hole change restarts the window instead of reading as a bend
        BendClassifier c;
        auto s = run(c, 0.6, [](double t) { return t < 0.3 ? 74.0 : 72.0; });
        for (auto st : s) assert(st != PitchState::Bend);
        assert(s.back() == PitchState::Stable);
    }
    {   // unpitched frames reset
        BendClassifier c;
        run(c, 0.3, [](double) { return 70.0; });
        assert(c.push(std::nullopt) == PitchState::Unpitched && c.push(70.0) == PitchState::Transition);
    }
    std::puts("bend_classifier_test: ok");
}
