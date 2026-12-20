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

std::unique_ptr<EngineCore::Jam> EngineCore::make_jam(JamParams p) const {
    auto j = std::make_unique<Jam>();
    if (p.recording || !p.backing.empty() || !p.part.empty())
        j->stream = std::make_unique<JamStream>(JamStream::Source{.recording = p.recording, .backing = std::move(p.backing), .part = std::move(p.part),
            .loop_start = p.loop_start, .loop_end = p.loop_end, .loop = p.loop, .from = p.from, .rate = p.rate}, sample_rate_);
    j->p = std::move(p);
    const auto give_up = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    while (j->stream && !j->stream->ready() && std::chrono::steady_clock::now() < give_up) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return j;
}

// Until the callback is done with everything before `sample`. If the clock stands still for a second
// the audio system is gone or stuck, and no callback is running.
void EngineCore::wait_past(std::uint64_t sample) const {
    auto give_up = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    for (auto last = clock(); alive() && clock() < sample && std::chrono::steady_clock::now() < give_up;) {
        if (clock() != last) last = clock(), give_up = std::chrono::steady_clock::now() + std::chrono::seconds(1);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

std::int64_t EngineCore::start_jam(JamParams p) {
    stop_jam();
    const bool placed = place(p);
    jam_ = make_jam(std::move(p));
    const auto soonest = std::int64_t(clock() + 2 * period_.load(std::memory_order_relaxed)) - std::int64_t(jam_->p.from);
    if (!placed) jam_->p.start_sample = std::max(jam_->p.start_sample, soonest);
    rt_jam_.store(jam_.get(), std::memory_order_release);
    unmute_.store(true, std::memory_order_release);  // a new jam gets a fresh output guard
    playing_.store(true, std::memory_order_release);
    return jam_->p.start_sample;
}

bool EngineCore::change_jam(JamParams p) {
    if (!playing()) return false;
    const auto two = 2 * std::uint64_t(period_.load(std::memory_order_relaxed));
    if (old_) {  // the change before this one
        wait_past(jam_->first() + kFade + two);
        // The callback looks at `before` only until the fade is over, so this is nobody else's now.
        old_.reset();
    }
    auto next = make_jam(std::move(p));
    if (clock() + two > next->first()) return false;
    next->before = jam_.get();
    rt_jam_.store(next.get(), std::memory_order_release);
    old_ = std::move(jam_);
    jam_ = std::move(next);
    return true;
}

void EngineCore::stop_jam() {
    if (!playing_.exchange(false, std::memory_order_acq_rel)) return;
    wait_past(clock() + 2 * period_.load(std::memory_order_relaxed));  // the callback may be mid-period with the old jam
    jam_.reset(), old_.reset();
}

double EngineCore::Jam::song_time(std::uint64_t s, double sample_rate) const noexcept {
    const auto len = p.loop_end - p.loop_start, rel = std::uint64_t(std::int64_t(s) - p.start_sample);
    return double(p.loop_start + (p.loop ? rel % len : std::min(rel, len))) / sample_rate * p.rate;
}

double EngineCore::song_time(std::uint64_t s) const noexcept {
    if (!playing()) return -1;
    const Jam* j = s < jam_->first() && old_ ? old_.get() : jam_.get();
    return s < j->first() ? -1 : j->song_time(s, sample_rate_);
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
    if (playing_.load(std::memory_order_acquire)) render_jams(t0, l, r, n);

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

void EngineCore::render_jams(std::uint64_t t0, float* l, float* r, std::uint32_t n) noexcept {
    Jam* const now = rt_jam_.load(std::memory_order_acquire);
    // Volumes move linearly across the period from the last rendered ones: no click on a jump.
    const float s0 = cur_stereo_, p0 = cur_part_;
    cur_stereo_ = mix_stereo_.load(std::memory_order_relaxed);
    cur_part_ = mix_part_.load(std::memory_order_relaxed);
    const float ds = (cur_stereo_ - s0) / float(n), dp = (cur_part_ - p0) / float(n);
    const auto click_len = sample_rate_ / 100;  // 10 ms
    const auto play = [&](Jam& jam, std::uint32_t i, float loud) {
        const auto& j = jam.p;
        const auto len = j.loop_end - j.loop_start;
        const double beat = j.bpm > 0 ? 60.0 / j.bpm * sample_rate_ : 0;
        // Before start_sample: count-in (clicks only, aligned to the loop's beat grid).
        const std::int64_t rel = std::int64_t(t0 + i) - j.start_sample;
        if (!j.loop && rel >= std::int64_t(len)) return;  // played through: silence until stopped
        if (rel >= std::int64_t(j.from) && jam.stream) {
            JamStream::Frame f;
            if (jam.stream->read(std::uint64_t(rel) - j.from, f)) {
                const float gs = loud * j.gain * (s0 + ds * float(i)), gp = loud * j.gain * (p0 + dp * float(i));
                l[i] += gs * f.l + gp * f.part_l;
                r[i] += gs * f.r + gp * f.part_r;
            } else late_.fetch_add(1, std::memory_order_relaxed);
        }
        if (beat > 0 && (rel < 0 || j.click)) {
            const double song = double(j.loop_start) + (rel >= 0 ? double(std::uint64_t(rel) % len) : double(rel));
            const double phase = std::fmod(song - j.beat_offset_sec * sample_rate_, beat);
            const double k = phase < 0 ? phase + beat : phase;
            if (k < click_len) {
                const auto nth = std::int64_t(std::floor((song - j.beat_offset_sec * sample_rate_) / beat));
                const bool first = j.beats_per_bar > 1 && nth % j.beats_per_bar == 0;
                const float c = loud * (first ? 0.45f : 0.3f) * float(std::sin(2 * std::numbers::pi * (first ? 2250.0 : 1500.0) * k / sample_rate_)) *
                                float(1.0 - k / click_len);
                l[i] += c;
                r[i] += c;
            }
        }
    };
    const auto first = now->first();
    // `before` is gone once the fade is over: from then on it isn't looked at.
    Jam* const before = now->before && t0 < first + kFade ? now->before : nullptr;
    for (std::uint32_t i = 0; i < n; ++i) {
        const float in = !before ? 1.0f : t0 + i < first ? 0.0f : std::min(1.0f, float(t0 + i - first) / kFade);
        if (in < 1) play(*before, i, 1 - in);
        if (in > 0 || !before) play(*now, i, in);
    }
}

}  // namespace f0craft::audio
