#include "ears.hpp"

#include "recorder.hpp"
#include "sound_card.hpp"

#include <tracktion_graph/tracktion_graph.h>

#include <chrono>
#include <cstring>
#include <thread>

namespace f0craft::desk {

// Tracktion's callback is a private base of its device manager.
Ears::Ears(te::Engine& e, SoundCard* card) : devices_(e.getDeviceManager().deviceManager), card_(card), tracktion_((juce::AudioIODeviceCallback*)&e.getDeviceManager()) {
    // The device manager calls its first callback first; the others after, in an order of its own.
    devices_.removeAudioCallback(tracktion_);
    devices_.addAudioCallback(this);
    devices_.addAudioCallback(tracktion_);
    devices_.addMidiInputDeviceCallback({}, this);
}

Ears::~Ears() {
    devices_.removeMidiInputDeviceCallback({}, this);
    devices_.removeAudioCallback(this);
}

void Ears::follow(Project* p) {
    te::EditPlaybackContext* c = nullptr;
    if (p) {
        auto& tr = p->edit->getTransport();
        tr.ensureContextAllocated();
        c = tr.getCurrentPlaybackContext();
        rate_ = p->speed();
    }
    context_.store(c);
    fresh_.store(true);
    while (busy_.load()) std::this_thread::yield();  // a callback may still use the one before
}

void Ears::tape(Recorder* r) {
    tape_.store(r);
    while (busy_.load()) std::this_thread::yield();
}

void Ears::audioDeviceStopped() {
    if (auto* r = tape_.load()) r->lost();
}

void Ears::audioDeviceAboutToStart(juce::AudioIODevice* d) {
    set_rate(std::uint32_t(d->getCurrentSampleRate()));
    restart_ = true;
    buffer_size_ = std::uint32_t(d->getCurrentBufferSizeSamples());
    in_latency_ = std::uint32_t(std::max(0, d->getInputLatencyInSamples()));
    out_latency_ = std::uint32_t(std::max(0, d->getOutputLatencyInSamples()));
    const auto setup = devices_.getAudioDeviceSetup();
    std::lock_guard lk(mu_);
    input_ = setup.inputDeviceName.toStdString(), output_ = setup.outputDeviceName.toStdString();
    inputs_ = d->getActiveInputChannels().countNumberOfSetBits(), outputs_ = d->getActiveOutputChannels().countNumberOfSetBits();
}

void Ears::audioDeviceIOCallbackWithContext(const float* const* in, int ins, float* const* out, int outs, int n, const juce::AudioIODeviceCallbackContext& ctx) {
    const auto t0 = clock();
    // Samples the card lost: time that passed beyond what it was given, in whole periods.
    const auto ns = ctx.hostTimeNs ? std::int64_t(*ctx.hostTimeNs) : std::int64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    std::uint64_t lost = 0;
    if (restart_.exchange(false)) base_ns_ = ns, played_ = 0;
    else if (const auto behind = std::int64_t(double(ns - base_ns_) * 1e-9 * sample_rate()) - std::int64_t(played_); behind >= n)
        lost = std::uint64_t(behind / n) * std::uint64_t(n);
    played_ += lost + std::uint64_t(n);
    Now now{.t0 = t0, .rate = rate_.load(std::memory_order_relaxed)};
    busy_.store(true);
    if (auto* c = context_.load())
        if (auto* ph = c->getNodePlayHead(); ph && ph->isPlaying()) {
            // Tracktion plays this period after us: from where its last one ended.
            now.at = ph->referenceSamplePositionToTimelinePosition(ph->getReferenceSampleRange().getEnd());
            const auto loop = ph->getLoopRange();
            now.playing = true, now.looping = ph->isLooping(), now.loop_from = loop.getStart(), now.loop_to = loop.getEnd();
        }
    if (fresh_.exchange(false)) said_ = {}, publish({.t0 = t0, .rate = now.rate});
    const bool goes_on = said_.playing && now.looping == said_.looping && now.loop_from == said_.loop_from && now.loop_to == said_.loop_to &&
                         now.rate == said_.rate && at(said_, std::int64_t(now.t0 - said_.t0)) == now.at;
    if (!now.playing || goes_on) publish(now);
    said_ = now;
    const float* mic = ins > 0 ? in[0] : nullptr;
    auto* tape = tape_.load();
    if (tape) {
        const auto p = this->now();
        tape->period(t0, mic, n, p.playing && p.t0 == t0, p.at);
    }

    for (int at = 0; at < n;) {
        const auto k = std::uint32_t(std::min(n - at, int(audio::kMaxBlock)));
        begin(k, at == 0 ? lost : 0);
        if (at == 0)
            for (Midi m; keys_.pop(m);) {
                push_midi({t0, m.status, m.d1, m.d2});
                if (tape) tape->key(t0, m.status, m.d1, m.d2);
            }
        run(t0 + std::uint64_t(at), mic ? mic + at : nullptr, outs > 0 ? out[0] + at : l_, outs > 1 ? out[1] + at : r_, k);
        at += int(k);
    }
    busy_.store(false);
    if (mic && monitor_.load(std::memory_order_relaxed))
        for (int c = 0; c < std::min(outs, 2); ++c)
            for (int i = 0; i < n; ++i) out[c][i] += mic[i];
    for (int c = 2; c < outs; ++c) std::memset(out[c], 0, std::size_t(n) * sizeof(float));
}

void Ears::handleIncomingMidiMessage(juce::MidiInput*, const juce::MidiMessage& m) {
    const auto* d = m.getRawData();
    if (const int size = m.getRawDataSize(); size == 2 || size == 3) keys_.push({d[0], d[1], std::uint8_t(size == 3 ? d[2] : 0)});
}

void Ears::publish(const Now& n) noexcept {
    const auto s = seq_.load(std::memory_order_relaxed);
    seq_.store(s + 1, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    t0_.store(n.t0, std::memory_order_relaxed), at_.store(n.at, std::memory_order_relaxed);
    loop_from_.store(n.loop_from, std::memory_order_relaxed), loop_to_.store(n.loop_to, std::memory_order_relaxed);
    now_rate_.store(n.rate, std::memory_order_relaxed), playing_.store(n.playing, std::memory_order_relaxed), looping_.store(n.looping, std::memory_order_relaxed);
    seq_.store(s + 2, std::memory_order_release);
}

Ears::Now Ears::now() const noexcept {
    for (;;) {
        const auto s = seq_.load(std::memory_order_acquire);
        if (s & 1) continue;
        const Now n{t0_.load(std::memory_order_relaxed), at_.load(std::memory_order_relaxed), loop_from_.load(std::memory_order_relaxed), loop_to_.load(std::memory_order_relaxed),
                    now_rate_.load(std::memory_order_relaxed), playing_.load(std::memory_order_relaxed), looping_.load(std::memory_order_relaxed)};
        std::atomic_thread_fence(std::memory_order_acquire);
        if (seq_.load(std::memory_order_relaxed) == s) return n;
    }
}

double Ears::song_time(std::uint64_t s) const noexcept {
    const auto n = now();
    if (!n.playing || (playing() && EngineCore::song_time(s) < 0)) return EngineCore::song_time(s);  // and the count-in, whatever Tracktion plays then
    const auto t = at(n, std::int64_t(s) - std::int64_t(n.t0));
    return t < 0 ? -1 : double(t) / sample_rate() * n.rate;
}

std::int64_t Ears::at(const Now& n, std::int64_t later) noexcept {
    auto t = n.at + later;
    if (const auto len = n.loop_to - n.loop_from; n.looping && len > 0 && n.at >= n.loop_from && n.at < n.loop_to)
        t = n.loop_from + ((t - n.loop_from) % len + len) % len;
    return t;
}

bool Ears::place(audio::JamParams& p) const {
    const auto n = now();
    if (!n.playing) return false;
    // The region starts where Tracktion was, or will be, at its start; on this pass if it loops. The song is Tracktion's.
    p.start_sample = std::int64_t(n.t0) - (n.at - std::int64_t(p.loop_start));
    p.from = 0;
    p.recording = nullptr, p.backing.clear(), p.part.clear();
    return true;
}

audio::EngineCore::Links Ears::links() const {
    std::lock_guard lk(mu_);
    return {inputs_ > 0, outputs_ > 0, input_, output_};
}

std::vector<audio::EngineCore::Device> Ears::devices(bool capture) const {
    std::vector<Device> out;
    if (card_) for (const auto& name : card_->names(capture)) out.push_back({name, {name}});
    return out;
}

void Ears::use_audio(const std::string& input_port, const std::string& output_device) {
    if (card_) juce::MessageManager::callAsync([card = card_, input_port, output_device] { card->use(input_port, output_device); });
}

audio::EngineCore::Choice Ears::choice() const {
    std::lock_guard lk(mu_);
    return {input_, output_};
}

}  // namespace f0craft::desk
