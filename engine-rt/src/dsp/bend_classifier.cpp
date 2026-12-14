#include "dsp/bend_classifier.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <utility>

namespace f0craft::dsp {

const char* to_string(PitchState s) {
    switch (s) {
        case PitchState::Unpitched: return "unpitched";
        case PitchState::Transition: return "transition";
        case PitchState::Stable: return "stable";
        case PitchState::Vibrato: return "vibrato";
        case PitchState::Bend: return "bend";
    }
    return "?";
}

BendClassifier::BendClassifier(ClassifierConfig cfg)
    : cfg_(cfg),
      window_(std::size_t(std::lround(cfg.window_sec / cfg.hop_sec))),
      min_window_(std::size_t(std::lround(cfg.min_window_sec / cfg.hop_sec))),
      hold_frames_(std::size_t(std::lround(cfg.bend_hold_sec / cfg.hop_sec))) {
    if (window_ < 4 || window_ > kMaxFrames || min_window_ > window_ || hold_frames_ > window_)
        throw std::invalid_argument("classifier window does not fit");
    for (std::size_t r = 0; r < kRates; ++r)
        for (std::size_t i = 0; i < window_; ++i) {
            const double w = 2 * std::numbers::pi * rate_hz(r) * double(i) * cfg_.hop_sec;
            sin_[r][i] = std::sin(w);
            cos_[r][i] = std::cos(w);
        }
}

namespace {
// Solves the 4x4 system m x = v in place (Gaussian elimination, partial pivoting).
bool solve4(double m[4][4], double v[4]) {
    for (int c = 0; c < 4; ++c) {
        int piv = c;
        for (int r = c + 1; r < 4; ++r) if (std::abs(m[r][c]) > std::abs(m[piv][c])) piv = r;
        if (std::abs(m[piv][c]) < 1e-12) return false;
        std::swap(m[c], m[piv]);
        std::swap(v[c], v[piv]);
        for (int r = c + 1; r < 4; ++r) {
            const double f = m[r][c] / m[c][c];
            for (int k = c; k < 4; ++k) m[r][k] -= f * m[c][k];
            v[r] -= f * v[c];
        }
    }
    for (int c = 3; c >= 0; --c) {
        for (int k = c + 1; k < 4; ++k) v[c] -= m[c][k] * v[k];
        v[c] /= m[c][c];
    }
    return true;
}
}  // namespace

// Least-squares fit p(t) = a + b t + c sin(wt) + d cos(wt) over a grid of vibrato
// rates; the best rate gives rate, peak-to-peak (2|c,d|) and drift (b * window).
// Spec §3.2 defines Δp_net as end-minus-start, but a 250 ms window holds only 1-2
// vibrato cycles, so that difference swings up to the full peak-to-peak with phase;
// the fitted trend is the phase-independent equivalent.
bool BendClassifier::fit_vibrato(std::size_t n, double mean) const noexcept {
    const double tc = (double(n) - 1) / 2.0;  // centre time (frames) keeps the system well conditioned
    double ss = 0;
    for (std::size_t i = 0; i < n; ++i) ss += (at(i) - mean) * (at(i) - mean);
    double best_res = ss, best_rate = 0, best_p2p = 0, best_drift = 0;
    for (std::size_t r = 0; r < kRates; ++r) {
        double m[4][4] = {}, v[4] = {};
        for (std::size_t i = 0; i < n; ++i) {
            const double basis[4] = {1.0, double(i) - tc, sin_[r][i], cos_[r][i]};
            const double y = at(i) - mean;
            for (int j = 0; j < 4; ++j) {
                v[j] += basis[j] * y;
                for (int k = 0; k < 4; ++k) m[j][k] += basis[j] * basis[k];
            }
        }
        double x[4] = {v[0], v[1], v[2], v[3]};
        if (!solve4(m, x)) continue;
        double res = 0;
        for (std::size_t i = 0; i < n; ++i) {
            const double e = x[0] + x[1] * (double(i) - tc) + x[2] * sin_[r][i] + x[3] * cos_[r][i] - (at(i) - mean);
            res += e * e;
        }
        if (res < best_res)
            best_res = res, best_rate = rate_hz(r), best_p2p = 2 * std::hypot(x[2], x[3]),
            best_drift = x[1] * double(n - 1);
    }
    return ss > 0 && 1.0 - best_res / ss >= cfg_.vibrato_min_fit_r2 && best_rate >= cfg_.vibrato_min_rate &&
           best_rate <= cfg_.vibrato_max_rate && best_p2p >= cfg_.vibrato_min_p2p && best_p2p <= cfg_.vibrato_max_p2p &&
           std::abs(best_drift) < cfg_.vibrato_max_net;
}

PitchState BendClassifier::push(std::optional<double> p) noexcept {
    if (!p) { reset(); return PitchState::Unpitched; }
    if (count_ && std::abs(*p - at(count_ - 1)) >= cfg_.note_jump) reset();  // hole/breath change
    buf_[head_] = *p;
    head_ = (head_ + 1) % kMaxFrames;
    count_ = std::min(count_ + 1, window_);
    return count_ < min_window_ ? PitchState::Transition : classify();
}

PitchState BendClassifier::classify() noexcept {
    const std::size_t n = count_;
    double sum = 0, lo = at(0), hi = at(0);
    for (std::size_t i = 0; i < n; ++i) sum += at(i), lo = std::min(lo, at(i)), hi = std::max(hi, at(i));
    const double mean = sum / n, net = at(n - 1) - at(0), p2p = hi - lo;
    direction_ = std::abs(net) < cfg_.stable_dev ? 0 : (net < 0 ? -1 : 1);

    // Vibrato before stable: the rules overlap (a ±20 cent vibrato is also within ±25 cents),
    // and an oscillation that fits a 4-8 Hz sinusoid is vibrato however narrow.
    if (p2p >= cfg_.vibrato_min_p2p && fit_vibrato(n, mean)) return PitchState::Vibrato;
    if (std::max(hi - mean, mean - lo) <= cfg_.stable_dev) { bend_level_.reset(); return PitchState::Stable; }

    if (std::abs(net) >= cfg_.bend_min_net) {
        const double dir = net < 0 ? -1.0 : 1.0, start = at(0);
        bool ok = true;
        double extreme = start;  // furthest point reached in the bend direction
        for (std::size_t i = 0; i < n && ok; ++i) {
            const double v = at(i);
            if ((v - extreme) * dir > 0) extreme = v;
            ok = (extreme - v) * dir <= cfg_.bend_max_reversal;
        }
        for (std::size_t i = n - std::min(n, hold_frames_); i < n && ok; ++i)
            ok = (at(i) - start) * dir >= cfg_.bend_min_net;
        if (ok) { bend_level_ = at(n - 1); return PitchState::Bend; }
    }
    // Hysteresis: once a bend is detected it lasts while the pitch stays at the bent
    // level, otherwise the window sliding off the pre-bend pitch reads as a transition.
    if (bend_level_ && std::abs(at(n - 1) - *bend_level_) <= cfg_.stable_dev) return PitchState::Bend;
    bend_level_.reset();
    return PitchState::Transition;
}

}  // namespace f0craft::dsp
