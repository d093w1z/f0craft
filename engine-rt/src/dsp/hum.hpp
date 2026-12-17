// Is what is heard mostly mains hum? One second at a time, the share of the power that lies on the multiples of
// 50 or 60 Hz, as experiments/record.py's background() does with an FFT.
#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace f0craft::dsp {

class HumDetector {
public:
    explicit HumDetector(std::uint32_t rate) : n_(rate) {
        for (int m = 0; m < 2; ++m)
            for (int k = 0; k < kMultiples; ++k) coeff_[m][k] = 2 * std::cos(2 * std::numbers::pi * kMains[m] * (k + 1) / rate);
    }
    // True once a second, when hz() is new.
    bool process(float x) {
        sum_ += double(x) * x;
        const double w = x * (0.5 - 0.5 * std::cos(2 * std::numbers::pi * i_ / n_));
        for (int m = 0; m < 2; ++m)
            for (int k = 0; k < kMultiples; ++k) {
                const double s = w + coeff_[m][k] * a_[m][k] - b_[m][k];
                b_[m][k] = a_[m][k], a_[m][k] = s;
            }
        if (++i_ < n_) return false;
        hz_ = 0;
        double most = 0.5 * sum_ / n_;
        for (int m = 0; m < 2; ++m) {
            double p = 0;  // of sines of these amplitudes: |X| = amplitude * n / 4 through this window
            for (int k = 0; k < kMultiples; ++k)
                p += 8 * (a_[m][k] * a_[m][k] + b_[m][k] * b_[m][k] - coeff_[m][k] * a_[m][k] * b_[m][k]) / n_ / n_;
            if (p > most) most = p, hz_ = kMains[m];
        }
        i_ = 0, sum_ = 0, a_ = {}, b_ = {};
        return true;
    }
    int hz() const { return hz_; }  // 50, 60, or 0 for no hum

private:
    static constexpr int kMultiples = 20;
    static constexpr int kMains[2] = {50, 60};
    std::uint32_t n_, i_ = 0;
    double sum_ = 0;
    int hz_ = 0;
    std::array<std::array<double, kMultiples>, 2> coeff_{}, a_{}, b_{};
};

}  // namespace f0craft::dsp
