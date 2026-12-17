#include "audio/engine_core.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <numbers>
#include <thread>

namespace f0craft::audio {

void EngineCore::set_rate(std::uint32_t sample_rate) {
    sample_rate_ = sample_rate;
    guard_ = OutputGuard(sample_rate_);
    for (std::uint32_t i = 0; i < kBurstLen; ++i) {
        const double w = 0.5 - 0.5 * std::cos(2 * std::numbers::pi * i / (kBurstLen - 1));
        burst_[i] = float(0.5 * w * std::sin(2 * std::numbers::pi * 1000.0 * i / sample_rate_));
    }
}

void EngineCore::start_jam(JamParams p) {
    stop_jam();
    jam_ = std::move(p);
    unmute_.store(true, std::memory_order_release);  // a new jam gets a fresh output guard
    playing_.store(true, std::memory_order_release);
}

void EngineCore::stop_jam() {
    if (!playing_.exchange(false, std::memory_order_acq_rel)) return;
    // The callback may be mid-period with the old jam_: wait until two periods have passed. If the
    // clock stands still for a second the audio system is gone or stuck, and no callback is running.
    const auto until = clock() + 2 * period_.load(std::memory_order_relaxed);
    const auto give_up = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    while (alive() && clock() < until && std::chrono::steady_clock::now() < give_up) std::this_thread::sleep_for(std::chrono::milliseconds(1));
}

double EngineCore::song_time(std::uint64_t s) const noexcept {
    if (!playing() || s < jam_.start_sample) return -1;
    const auto len = jam_.loop_end - jam_.loop_start;
    const auto rel = s - jam_.start_sample;
    return double(jam_.loop_start + (jam_.loop ? rel % len : std::min(rel, len))) / sample_rate_ * jam_.rate;
}

void EngineCore::begin(std::uint32_t n, std::uint64_t lost) noexcept {
    period_.store(n, std::memory_order_relaxed);
    if (lost) lost_.fetch_add(lost, std::memory_order_relaxed);
}

void EngineCore::push_midi(const MidiEvent& m) noexcept {
    if (!midi.push(m)) midi_drops_.fetch_add(1, std::memory_order_relaxed);
}

// Mic -> DSP worker.
void EngineCore::push_input(std::uint64_t first_sample, const float* in, std::uint32_t n) noexcept {
    float peak = input_peak_.load(std::memory_order_relaxed);  // a reader's reset may lose one period: harmless
    for (std::uint32_t i = 0; i < n; ++i) peak = std::max(peak, std::abs(in[i]));
    input_peak_.store(peak, std::memory_order_relaxed);
    InputBlock blk;  // on the stack: 4 KB, fine for the RT thread
    for (std::uint32_t at = 0; at < n; at += blk.n) {
        blk.first_sample = first_sample + at;
        blk.n = std::min(n - at, kMaxBlock);
        std::memcpy(blk.s, in + at, blk.n * sizeof(float));
        if (!input.push(blk)) input_drops_.fetch_add(1, std::memory_order_relaxed);
    }
}

void EngineCore::run(std::uint64_t t0, const float* in, float* l, float* r, std::uint32_t n) noexcept {
    if (in) push_input(t0, in, n);
    std::memset(l, 0, n * sizeof(float));
    std::memset(r, 0, n * sizeof(float));
    if (playing_.load(std::memory_order_acquire)) render_jam(t0, l, r, n);

    const auto b = burst_at_.load(std::memory_order_acquire);
    if (b != UINT64_MAX && b < t0 + n && b + kBurstLen > t0) {
        for (std::uint32_t i = 0; i < n; ++i) {
            const auto t = t0 + i;
            if (t >= b && t < b + kBurstLen) {
                l[i] += burst_[t - b];
                r[i] += burst_[t - b];
            }
        }
    }

    if (unmute_.exchange(false, std::memory_order_acq_rel)) guard_.reset();
    switch (guard_.process(l, r, n)) {
        case OutputGuard::Result::limited: limited_.fetch_add(1, std::memory_order_relaxed); break;
        case OutputGuard::Result::muted: out_muted_.store(true, std::memory_order_relaxed); break;
        case OutputGuard::Result::clean: break;
    }
    if (!guard_.muted()) out_muted_.store(false, std::memory_order_relaxed);

    clock_.store(t0 + n, std::memory_order_release);
}

void EngineCore::render_jam(std::uint64_t t0, float* l, float* r, std::uint32_t n) noexcept {
    const auto& j = jam_;
    const auto frames = j.stereo.size() / 2, part_frames = j.part.size() / 2;
    const auto len = j.loop_end - j.loop_start;
    // Volumes move linearly across the period from the last rendered ones: no click on a jump.
    const float s0 = cur_stereo_, p0 = cur_part_;
    cur_stereo_ = mix_stereo_.load(std::memory_order_relaxed);
    cur_part_ = mix_part_.load(std::memory_order_relaxed);
    const float ds = (cur_stereo_ - s0) / float(n), dp = (cur_part_ - p0) / float(n);
    const double beat = j.bpm > 0 ? 60.0 / j.bpm * sample_rate_ : 0;
    const auto click_len = sample_rate_ / 100;  // 10 ms
    for (std::uint32_t i = 0; i < n; ++i) {
        const auto t = t0 + i;
        // Before start_sample: count-in (clicks only, aligned to the loop's beat grid).
        const std::int64_t rel = std::int64_t(t) - std::int64_t(j.start_sample);
        if (!j.loop && rel >= std::int64_t(len)) continue;  // played through: silence until stopped
        const std::uint64_t pos = rel >= 0 ? j.loop_start + std::uint64_t(rel) % len : 0;
        const float gs = j.gain * (s0 + ds * float(i)), gp = j.gain * (p0 + dp * float(i));
        if (rel >= 0 && pos < frames) {
            l[i] += gs * j.stereo[2 * pos];
            r[i] += gs * j.stereo[2 * pos + 1];
        }
        if (rel >= 0 && pos < part_frames) {
            l[i] += gp * j.part[2 * pos];
            r[i] += gp * j.part[2 * pos + 1];
        }
        if (beat > 0 && (rel < 0 || j.click)) {
            const double song = rel >= 0 ? double(pos) : double(j.loop_start) + double(rel);
            const double phase = std::fmod(song - j.beat_offset_sec * sample_rate_, beat);
            const double k = phase < 0 ? phase + beat : phase;
            if (k < click_len) {
                const auto nth = std::int64_t(std::floor((song - j.beat_offset_sec * sample_rate_) / beat));
                const bool first = j.beats_per_bar > 1 && nth % j.beats_per_bar == 0;
                const float c = (first ? 0.45f : 0.3f) * float(std::sin(2 * std::numbers::pi * (first ? 2250.0 : 1500.0) * k / sample_rate_)) *
                                float(1.0 - k / click_len);
                l[i] += c;
                r[i] += c;
            }
        }
    }
}

}  // namespace f0craft::audio
