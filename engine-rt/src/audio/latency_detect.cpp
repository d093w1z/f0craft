#include "audio/latency_detect.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

namespace f0craft::audio {

std::optional<Detection> detect_burst(const float* capture, std::size_t n_capture, const float* burst,
                                      std::size_t n_burst, double tone_hz, double sample_rate,
                                      double min_snr_db) {
    if (n_capture < n_burst + 1) return std::nullopt;
    // Quadrature twin of the burst: same window, tone shifted by 90°. The window is recovered
    // from the burst itself (|burst| / |sin| is unstable near zero crossings), so rebuild it.
    std::vector<double> in_phase(n_burst), quad(n_burst);
    double peak = 0;
    for (std::size_t i = 0; i < n_burst; ++i) peak = std::max(peak, double(std::abs(burst[i])));
    for (std::size_t i = 0; i < n_burst; ++i) {
        const double w = peak * (0.5 - 0.5 * std::cos(2 * std::numbers::pi * double(i) / double(n_burst - 1)));
        const double ph = 2 * std::numbers::pi * tone_hz * double(i) / sample_rate;
        in_phase[i] = w * std::sin(ph);
        quad[i] = w * std::cos(ph);
    }

    // ponytail: O(n·m) time-domain correlation (~0.5 s x 10 ms = 11 M MACs per burst, a few ms);
    // switch to FFT correlation if the window or burst grows.
    const std::size_t lags = n_capture - n_burst + 1;
    std::vector<double> env(lags);
    for (std::size_t k = 0; k < lags; ++k) {
        double a = 0, b = 0;
        for (std::size_t i = 0; i < n_burst; ++i) {
            a += capture[k + i] * in_phase[i];
            b += capture[k + i] * quad[i];
        }
        env[k] = std::hypot(a, b);
    }

    const double top = *std::max_element(env.begin(), env.end());
    std::vector<double> sorted(env);
    std::nth_element(sorted.begin(), sorted.begin() + sorted.size() / 2, sorted.end());
    const double median = sorted[sorted.size() / 2];
    const double snr_db = 20 * std::log10(top / (median + 1e-12));
    if (top <= 0 || snr_db < min_snr_db) return std::nullopt;

    const double floor = top * 0.5;  // within 6 dB of the strongest arrival
    for (std::size_t k = 1; k + 1 < lags; ++k)
        if (env[k] >= floor && env[k] >= env[k - 1] && env[k] >= env[k + 1]) return Detection{k, snr_db};
    return Detection{std::size_t(std::max_element(env.begin(), env.end()) - env.begin()), snr_db};
}

}  // namespace f0craft::audio
