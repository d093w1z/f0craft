// Round-trip latency detection for the loopback calibrator (spec §3.1). Not RT code: runs on
// the DSP worker after the capture window is collected.
//
// The burst is a Hann-windowed 1 kHz tone. Its raw cross-correlation repeats every 1 ms with
// nearly equal peaks, so a raw "first peak" pick can land whole cycles early. Instead the
// capture is correlated with the burst and with its 90°-shifted twin, and the magnitude of the
// pair (the correlation envelope) is used: one smooth peak at the true lag. The first-arrival
// rule (earliest local maximum within 6 dB of the strongest) keeps a loud room reflection
// from winning over the direct path.
#pragma once

#include <cstddef>
#include <optional>

namespace f0craft::audio {

struct Detection {
    std::size_t lag;    // samples from burst start to its arrival in the capture
    double snr_db;      // envelope peak over the envelope's median
};

// burst: n_burst samples of a windowed tone at tone_hz. capture: starts at the sample the
// burst was emitted. Returns nullopt when no arrival stands min_snr_db above the noise.
std::optional<Detection> detect_burst(const float* capture, std::size_t n_capture, const float* burst,
                                      std::size_t n_burst, double tone_hz, double sample_rate,
                                      double min_snr_db = 15.0);

}  // namespace f0craft::audio
