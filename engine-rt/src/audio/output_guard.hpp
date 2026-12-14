#pragma once
// The last stage before the speakers, run in the audio callback: a peak limiter (instant attack,
// 50 ms release) so a loud mix never clips the output, and a mute that latches when the mix holds
// a NaN, an infinity or a runaway level (far past full scale: a bug, not music) until reset().
// No allocation, no locks: plain arithmetic over the period.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace f0craft::audio {

class OutputGuard {
public:
    static constexpr float kCeiling = 0.98f;  // about -0.2 dBFS
    static constexpr float kRunaway = 8.0f;   // +18 dBFS
    enum class Result { clean, limited, muted };

    explicit OutputGuard(double sample_rate) noexcept : release_(float(1.0 / (0.05 * sample_rate))) {}

    Result process(float* l, float* r, std::size_t n) noexcept {
        if (!muted_)
            for (std::size_t i = 0; i < n; ++i)
                if (!std::isfinite(l[i]) || !std::isfinite(r[i]) || std::abs(l[i]) > kRunaway || std::abs(r[i]) > kRunaway) {
                    muted_ = true;
                    break;
                }
        if (muted_) {
            std::memset(l, 0, n * sizeof(float));
            std::memset(r, 0, n * sizeof(float));
            gain_ = 1.0f;
            return Result::muted;
        }
        bool hit = false;
        for (std::size_t i = 0; i < n; ++i) {
            const float peak = std::max(std::abs(l[i]), std::abs(r[i]));
            if (peak * gain_ > kCeiling) gain_ = kCeiling / peak, hit = true;
            l[i] *= gain_;
            r[i] *= gain_;
            gain_ += (1.0f - gain_) * release_;
        }
        return hit ? Result::limited : Result::clean;
    }
    bool muted() const noexcept { return muted_; }
    void reset() noexcept { muted_ = false, gain_ = 1.0f; }

private:
    float release_;
    float gain_ = 1.0f;
    bool muted_ = false;
};

}  // namespace f0craft::audio
