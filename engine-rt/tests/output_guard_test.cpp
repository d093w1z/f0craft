#include "audio/output_guard.hpp"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <limits>
#include <vector>

using f0craft::audio::OutputGuard;

int main() {
    OutputGuard g(48000);
    std::vector<float> l(256), r(256);

    // Quiet audio passes untouched.
    for (std::size_t i = 0; i < l.size(); ++i) l[i] = r[i] = 0.5f * std::sin(0.05f * float(i));
    const auto before = l;
    assert(g.process(l.data(), r.data(), l.size()) == OutputGuard::Result::clean);
    assert(l == before);

    // Too loud: held under the ceiling, and the gain comes back within the release.
    for (std::size_t i = 0; i < l.size(); ++i) l[i] = r[i] = 2.0f * std::sin(0.05f * float(i));
    assert(g.process(l.data(), r.data(), l.size()) == OutputGuard::Result::limited);
    for (float x : l) assert(std::abs(x) <= OutputGuard::kCeiling + 1e-6f);
    for (int k = 0; k < 100; ++k) {  // half a second of quiet
        std::fill(l.begin(), l.end(), 0.1f), std::fill(r.begin(), r.end(), 0.1f);
        g.process(l.data(), r.data(), l.size());
    }
    assert(std::abs(l.back() - 0.1f) < 1e-3f);

    // A NaN mutes this period and every one after it, until reset.
    l[10] = std::numeric_limits<float>::quiet_NaN();
    assert(g.process(l.data(), r.data(), l.size()) == OutputGuard::Result::muted);
    for (float x : l) assert(x == 0.0f);
    std::fill(l.begin(), l.end(), 0.1f), std::fill(r.begin(), r.end(), 0.1f);
    assert(g.process(l.data(), r.data(), l.size()) == OutputGuard::Result::muted && l[0] == 0.0f);
    g.reset();
    std::fill(l.begin(), l.end(), 0.1f), std::fill(r.begin(), r.end(), 0.1f);
    assert(g.process(l.data(), r.data(), l.size()) == OutputGuard::Result::clean && l[0] == 0.1f);

    // A runaway level mutes too.
    r[3] = 100.0f;
    assert(g.process(l.data(), r.data(), l.size()) == OutputGuard::Result::muted);
    std::puts("output_guard_test: ok");
}
