#include "dsp/hum.hpp"

#include <cassert>
#include <functional>
#include <random>

int main() {
    const auto heard = [](const std::function<double(double)>& f) {
        f0craft::dsp::HumDetector h(48000);
        for (int i = 0; i < 2 * 48000; ++i) h.process(float(f(i / 48000.0)));
        return h.hz();
    };
    const auto sine = [](double hz, double t) { return std::sin(2 * std::numbers::pi * hz * t); };
    std::mt19937 rng(1);
    std::normal_distribution<double> noise(0, 1);
    assert(heard([&](double) { return 0.0; }) == 0);
    assert(heard([&](double) { return 0.01 * noise(rng); }) == 0);
    for (double mains : {50.0, 60.0})  // the mains wander a little; overtones louder than the hum itself, as a small mic hears it
        assert(heard([&](double t) { return 0.003 * sine(1.002 * mains, t) + 0.008 * sine(3.006 * mains, t) + 0.002 * noise(rng); }) == int(mains));
    assert(heard([&](double t) { return 0.004 * sine(50, t) + 0.01 * noise(rng); }) == 0);  // there, but not what is loud
    assert(heard([&](double t) { return 0.1 * sine(110, t) + 0.05 * sine(220, t); }) == 0);   // an open A string
    assert(heard([&](double t) { return 0.1 * sine(196, t) + 0.05 * sine(392, t); }) == 0);   // and a G
}
