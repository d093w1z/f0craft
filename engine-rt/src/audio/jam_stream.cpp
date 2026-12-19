#include "audio/jam_stream.hpp"

#ifdef F0CRAFT_RUBBERBAND
#include <rubberband/RubberBandStretcher.h>
#else
namespace RubberBand { class RubberBandStretcher {}; }
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace f0craft::audio {

namespace {
constexpr std::array kPartials{1.0, 0.45, 0.25, 0.12, 0.06};
constexpr double kAttack = 0.008, kRelease = 0.08, kDecay = 1.2;
double loudness(const SynthNote& n) { return 0.35 + 0.65 * n.velocity / 127.0; }
double held(const SynthNote& n) { return std::max(n.duration_sec, 0.05); }
}  // namespace

Synth::Synth(std::vector<SynthNote> notes, std::uint32_t sample_rate)
    : notes_(std::move(notes)), sr_(sample_rate), decay_(std::exp(-kDecay / sample_rate)) {
    std::stable_sort(notes_.begin(), notes_.end(), [](const auto& a, const auto& b) { return a.start_sec < b.start_sec; });
    // As loud as it can be without the whole song being made first to find its peak: the partials of
    // one note add up to 1.4 at most, and notes that sound together nearly as their powers do.
    std::vector<std::pair<double, double>> steps;
    for (const auto& n : notes_) {
        const double p = loudness(n) * loudness(n);
        steps.emplace_back(n.start_sec, p), steps.emplace_back(n.start_sec + held(n), -p);
    }
    std::sort(steps.begin(), steps.end());
    double sum = 0, most = 0;
    for (const auto& [t, p] : steps) most = std::max(most, sum += p);
    if (most > 0) gain_ = float(0.5 / (1.4 * std::sqrt(most)));
}

void Synth::start(const SynthNote& n, std::uint64_t i) {
    Voice v{.i = i, .len = std::uint64_t((held(n) + kRelease) * sr_), .dur = held(n),
            .fade = loudness(n) * std::exp(-kDecay * double(i) / sr_), .a = {}, .b = {}, .c = {}, .partials = 0};
    if (i >= v.len) return;
    // Each partial is a resonator, y[i] = 2 cos(w) y[i-1] - y[i-2]: no sine per sample.
    const double f0 = 440.0 * std::exp2((n.midi - 69) / 12);
    for (auto& k = v.partials; k < kPartials.size() && f0 * double(k + 1) < sr_ / 2; ++k) {
        const double w = 2 * std::numbers::pi * f0 * double(k + 1) / sr_;
        v.a[k] = kPartials[k] * std::sin(w * double(i)), v.b[k] = kPartials[k] * std::sin(w * (double(i) - 1)), v.c[k] = 2 * std::cos(w);
    }
    voices_.push_back(v);
}

void Synth::add(std::uint64_t at, std::uint32_t n, float* out, std::size_t stride) {
    const auto begins = [&](const SynthNote& x) { return std::uint64_t(x.start_sec * sr_); };
    if (at != next_at_) {  // the beginning, or a loop gone round: the notes that sound here already
        voices_.clear();
        for (next_note_ = 0; next_note_ < notes_.size() && begins(notes_[next_note_]) < at; ++next_note_)
            start(notes_[next_note_], at - begins(notes_[next_note_]));
    }
    next_at_ = at + n;
    for (std::uint32_t done = 0; done < n;) {  // as far as the next note at a time
        for (; next_note_ < notes_.size() && begins(notes_[next_note_]) <= at + done; ++next_note_) start(notes_[next_note_], 0);
        const auto upto = next_note_ < notes_.size() ? std::uint32_t(std::min<std::uint64_t>(n, begins(notes_[next_note_]) - at)) : n;
        for (auto& v : voices_)
            for (std::uint32_t k = done; k < upto && v.i < v.len; ++k, ++v.i, v.fade *= decay_) {
                const double t = double(v.i) / sr_;
                double y = 0;
                for (std::size_t p = 0; p < v.partials; ++p) {
                    y += v.a[p];
                    const double next = v.c[p] * v.a[p] - v.b[p];
                    v.b[p] = v.a[p], v.a[p] = next;
                }
                const float x = gain_ * float(y * v.fade * std::min(1.0, t / kAttack) * std::clamp((v.dur + kRelease - t) / kRelease, 0.0, 1.0));
                out[k * stride] += x, out[k * stride + 1] += x;
            }
        std::erase_if(voices_, [](const Voice& v) { return v.i >= v.len; });
        done = upto;
    }
}

bool JamStream::can_stretch() noexcept {
#ifdef F0CRAFT_RUBBERBAND
    return true;
#else
    return false;
#endif
}

JamStream::JamStream(Source s, std::uint32_t sample_rate)
    : s_(std::move(s)), backing_(std::move(s_.backing), sample_rate), part_(std::move(s_.part), sample_rate) {
    const auto len = s_.loop_end - s_.loop_start;
    song_start_ = std::uint64_t(std::llround(double(s_.loop_start) * s_.rate));
    song_len_ = std::max<std::uint64_t>(1, std::uint64_t(std::llround(double(len) * s_.rate)));
    if (s_.recording && s_.rate != 1.0) {
#ifdef F0CRAFT_RUBBERBAND
        // The ratio is of whole frames, so that every time round the loop takes exactly its length.
        const double ratio = double(len) / double(song_len_);
        song_from_ = std::uint64_t(std::llround(double(s_.from) / ratio));
        using R = RubberBand::RubberBandStretcher;
        stretcher_ = std::make_unique<R>(sample_rate, 2, R::OptionProcessRealTime | R::OptionEngineFiner | R::OptionThreadingNever, ratio);
        stretcher_->setMaxProcessSize(kBlock);
        fed_ = -std::int64_t(stretcher_->getPreferredStartPad());  // what comes before, not silence
        skip_ = stretcher_->getStartDelay();
#else
        throw std::runtime_error("this version can't change the speed of a recording");
#endif
    }
    thread_ = std::thread([this] { run(); });
}

JamStream::~JamStream() {
    stop_ = true;
    thread_.join();
}

void JamStream::song(std::int64_t i, std::uint32_t n, float* l, float* r) const {
    const auto& x = *s_.recording;
    const auto frames = std::int64_t(x.size() / 2);
    for (std::uint32_t k = 0; k < n; ++k) {
        std::int64_t at = std::int64_t(song_from_) + i + k;
        if (s_.loop && at >= 0) at %= std::int64_t(song_len_);
        at += std::int64_t(song_start_);
        const bool in = at >= 0 && at < frames;
        l[k] = in ? x[std::size_t(2 * at)] : 0.0f, r[k] = in ? x[std::size_t(2 * at + 1)] : 0.0f;
    }
}

void JamStream::record(std::uint64_t k, Block& b) {
    float l[kBlock], r[kBlock];
#ifdef F0CRAFT_RUBBERBAND
    if (stretcher_) {
        float* const ch[2] = {l, r};
        for (std::uint32_t done = 0; done < kBlock && !stop_;) {
            const int there = stretcher_->available();
            if (there <= 0) {
                song(fed_, kBlock, l, r);
                stretcher_->process(ch, kBlock, false);
                fed_ += kBlock;
            } else if (skip_) {
                skip_ -= stretcher_->retrieve(ch, std::min<std::size_t>({skip_, std::size_t(there), kBlock}));
            } else {
                const auto got = std::uint32_t(stretcher_->retrieve(ch, std::min<std::size_t>(std::size_t(there), kBlock - done)));
                for (std::uint32_t i = 0; i < got; ++i) b.f[done + i].l = l[i], b.f[done + i].r = r[i];
                done += got;
            }
        }
        return;
    }
#endif
    song_from_ = s_.from;
    song(std::int64_t(k), kBlock, l, r);
    for (std::uint32_t i = 0; i < kBlock; ++i) b.f[i].l = l[i], b.f[i].r = r[i];
}

void JamStream::run() {
    const auto len = s_.loop_end - s_.loop_start;
    Block b;
    for (std::uint64_t k = 0; !stop_; k += kBlock) {
        b.first = k;
        b.f.fill({});
        if (s_.recording) record(k, b);
        for (std::uint32_t done = 0; done < kBlock;) {  // in pieces that don't cross the loop's end
            const auto rel = s_.from + k + done, at = s_.loop ? rel % len : rel;
            const auto n = s_.loop ? std::uint32_t(std::min<std::uint64_t>(kBlock - done, len - at)) : kBlock - done;
            backing_.add(s_.loop_start + at, n, &b.f[done].l, 4);
            part_.add(s_.loop_start + at, n, &b.f[done].part_l, 4);
            done += n;
        }
        while (!queue_.push(b)) {
            if (stop_) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        made_.store(k + kBlock, std::memory_order_release);
    }
}

}  // namespace f0craft::audio
