#include "audio/aaudio_engine.hpp"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <stdexcept>
#include <utility>

namespace f0craft::audio {

namespace {

constexpr int kRate = 48000;  // the system converts if the device runs at another

std::int64_t now_ns(clockid_t clock) {
    timespec ts;
    clock_gettime(clock, &ts);
    return std::int64_t(ts.tv_sec) * 1'000'000'000 + ts.tv_nsec;
}

}  // namespace

void AAudioEngine::CloseStream::operator()(AAudioStream* s) const {
    AAudioStream_requestStop(s);
    AAudioStream_close(s);  // returns once no callback is running
}

AAudioEngine::AAudioEngine(aaudio_input_preset_t preset) : EngineCore(kRate), preset_(preset), gain_((preset == AAUDIO_INPUT_PRESET_UNPROCESSED ? 8.0f : 1.0f) / 32768.0f) {
    if (!start()) throw std::runtime_error("cannot open the phone's audio: " + error_);
}

AAudioEngine::~AAudioEngine() {
    stop();
    while (!midi_in_.empty()) remove_midi(midi_in_.begin()->first);
}

AAudioEngine::Stream AAudioEngine::open(aaudio_direction_t direction) {
    const bool output = direction == AAUDIO_DIRECTION_OUTPUT;
    AAudioStreamBuilder* b = nullptr;
    AAudio_createStreamBuilder(&b);
    AAudioStreamBuilder_setDirection(b, direction);
    AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setSharingMode(b, AAUDIO_SHARING_MODE_EXCLUSIVE);  // shared if it can't be
    AAudioStreamBuilder_setFormat(b, output ? AAUDIO_FORMAT_PCM_FLOAT : AAUDIO_FORMAT_PCM_I16);  // fast mic paths may take only 16 bits
    AAudioStreamBuilder_setSampleRate(b, kRate);
    AAudioStreamBuilder_setChannelCount(b, output ? 2 : 1);
    if (output) {
        AAudioStreamBuilder_setDataCallback(b, [](AAudioStream*, void* self, void* data, std::int32_t n) -> aaudio_data_callback_result_t {
            static_cast<AAudioEngine*>(self)->process(static_cast<float*>(data), std::uint32_t(n));
            return AAUDIO_CALLBACK_RESULT_CONTINUE;
        }, this);
    } else {
        AAudioStreamBuilder_setInputPreset(b, preset_);
    }
    AAudioStreamBuilder_setErrorCallback(b, [](AAudioStream*, void* self, aaudio_result_t) {
        static_cast<AAudioEngine*>(self)->broken_.store(true, std::memory_order_release);  // reconnect() opens new ones
    }, this);
    AAudioStream* s = nullptr;
    const auto result = AAudioStreamBuilder_openStream(b, &s);
    AAudioStreamBuilder_delete(b);
    if (result != AAUDIO_OK) {
        error_ = std::string(output ? "output: " : "microphone: ") + AAudio_convertResultToText(result);
        return nullptr;
    }
    return Stream(s);
}

bool AAudioEngine::start() {
    broken_ = false;
    in_ = open(AAUDIO_DIRECTION_INPUT);
    if (!in_) return false;
    out_ = open(AAUDIO_DIRECTION_OUTPUT);
    if (!out_) return stop(), false;
    const int burst = AAudioStream_getFramesPerBurst(out_.get());
    AAudioStream_setBufferSizeInFrames(out_.get(), 2 * burst);
    buffer_size_ = std::uint32_t(burst);
    drift_ = std::uint32_t(AAudioStream_getFramesPerBurst(in_.get()));
    fresh_ = true, mic_state_ = Mic::draining, window_ = 0, skip_ = 0, dropouts_ = 0;
    for (auto* s : {in_.get(), out_.get()})
        if (const auto r = AAudioStream_requestStart(s); r != AAUDIO_OK) {
            error_ = AAudio_convertResultToText(r);
            return stop(), false;
        }
    return true;
}

void AAudioEngine::stop() {
    out_.reset();  // first: its callback reads the other
    in_.reset();
    synced_ = false;
    std::lock_guard lk(anchor_mu_);
    anchor_.reset();
}

void AAudioEngine::process(float* out, std::uint32_t n) noexcept {
    const std::int64_t written = AAudioStream_getFramesWritten(out_.get());
    if (fresh_) out_base_.store(std::int64_t(next_) - written, std::memory_order_release), fresh_ = false;  // new stream, same clock
    const auto at = std::uint64_t(std::max<std::int64_t>(out_base_.load(std::memory_order_relaxed) + written, std::int64_t(next_)));
    const auto lost = at - next_;
    // On some paths the counter doesn't move on after a dropout, and only this says there was one.
    // How long it was isn't told: a period is counted.
    const std::int32_t dropouts = AAudioStream_getXRunCount(out_.get()) + AAudioStream_getXRunCount(in_.get());
    begin(n, lost ? lost : dropouts > dropouts_ ? n : 0);
    dropouts_ = dropouts;
    next_ = at + n;
    for (std::uint32_t done = 0; done < n;) {
        const std::uint32_t k = std::min(n - done, kPiece);
        run(at + done, nullptr, l_.data(), r_.data(), k);
        for (std::uint32_t i = 0; i < k; ++i) out[2 * (done + i)] = l_[i], out[2 * (done + i) + 1] = r_[i];
        done += k;
    }
    read_mic(n);
}

// Hands on whatever the mic has, at its own place on the master clock: its frame number plus a fixed
// distance. Sound that comes late is then only late, and nothing is cut or filled in.
void AAudioEngine::read_mic(std::uint32_t n) noexcept {
    AAudioStream* in = in_.get();
    const auto read = [&] { return std::max(0, AAudioStream_read(in, raw_.data(), std::int32_t(kPiece), 0)); };
    if (mic_state_ == Mic::draining) {  // what piled up while the streams were starting
        while (read() == std::int32_t(kPiece)) {}
        if ((window_ += n) > kRate / 5) mic_state_ = Mic::settling, window_ = 0, ahead_ = INT64_MIN;
        return;
    }
    const std::int64_t base = in_base_.load(std::memory_order_relaxed);
    const bool running = mic_state_ == Mic::running;
    if (running)
        for (std::int32_t got = int(kPiece); got == std::int32_t(kPiece);) {
            const auto first = base + AAudioStream_getFramesRead(in);
            got = read();
            for (std::int32_t i = 0; i < got; ++i) mic_[i] = float(raw_[i]) * gain_;
            const auto left_out = std::int32_t(std::min<std::int64_t>(skip_, got));
            skip_ -= left_out;
            if (got > left_out) push_input(std::uint64_t(first + left_out), mic_.data() + left_out, std::uint32_t(got - left_out));
        }
    else
        while (read() == std::int32_t(kPiece)) {}
    // How far the mic's newest sample usually is ahead of the clock: the middle value, found by stepping
    // towards each new one. A callback or a delivery that comes late, and then catches up, hardly moves it.
    const auto now = (running ? base : 0) + AAudioStream_getFramesRead(in) - std::int64_t(next_);
    if (ahead_ == INT64_MIN) ahead_ = now;
    const int step = running ? 1 : 4;
    ahead_ += now > ahead_ ? step : now < ahead_ ? -step : 0;
    if ((window_ += n) < (running ? kRate : kRate / 2)) return;
    window_ = 0;
    if (!running) {
        in_base_.store(-ahead_, std::memory_order_release);
        synced_.store(true, std::memory_order_release);
        mic_state_ = Mic::running;
        ahead_ = 0;
    } else if (std::abs(ahead_) > std::int64_t(drift_)) {
        // The mic's clock isn't the speaker's (a USB mic), or one of them stopped for a while: step back in
        // line. Stepping back, the places already filled can't be filled twice, so as many of the next
        // samples are left out.
        skip_ = std::max<std::int64_t>(0, ahead_);
        in_base_.store(base - ahead_, std::memory_order_release);
        begin(n, std::uint64_t(std::abs(ahead_)));
        (ahead_ < 0 ? mic_missed_ : speaker_paused_).fetch_add(std::abs(ahead_), std::memory_order_relaxed);
        ahead_ = 0;
    }
}

void AAudioEngine::update_anchor() {
    std::int64_t out_frame, out_ns, in_frame, in_ns;
    if (!synced_.load(std::memory_order_acquire) || !in_ || !out_ ||
        AAudioStream_getTimestamp(out_.get(), CLOCK_MONOTONIC, &out_frame, &out_ns) != AAUDIO_OK)
        return;
    const double played = double(out_frame + out_base_.load(std::memory_order_acquire));
    const double played_now = played + double(now_ns(CLOCK_MONOTONIC) - out_ns) * 1e-9 * kRate;
    std::lock_guard lk(anchor_mu_);
    // The port's time is any steady moment before the sound is heard: fixed once per stream.
    const double out_latency = anchor_ ? anchor_->out_latency : std::max(0.0, double(clock()) - played_now);
    double in_latency = 0;  // unknown: some phones don't time the mic on its fast path
    if (AAudioStream_getTimestamp(in_.get(), CLOCK_MONOTONIC, &in_frame, &in_ns) == AAUDIO_OK) {
        // What the mic was recording at that same moment, on the master clock: later than `played` by the round trip.
        const double recorded = double(in_frame + in_base_.load(std::memory_order_acquire)) + double(out_ns - in_ns) * 1e-9 * kRate;
        in_latency = std::max(0.0, recorded - played - out_latency);
    }
    anchor_ = Anchor{played, out_ns, out_latency, in_latency};
}

std::optional<AAudioEngine::Anchor> AAudioEngine::anchor() const {
    std::lock_guard lk(anchor_mu_);
    return anchor_;
}

std::int64_t AAudioEngine::heard_at_epoch_us(std::uint64_t s) const {
    const auto a = anchor();
    if (!a) return 0;
    const std::int64_t offset = now_ns(CLOCK_REALTIME) - now_ns(CLOCK_MONOTONIC);
    return (a->at_ns + offset) / 1000 + std::int64_t((double(s) - a->played) / kRate * 1e6);
}

std::int64_t AAudioEngine::sample_to_epoch_us(std::uint64_t s) const {
    const auto a = anchor();
    return a ? heard_at_epoch_us(s) - std::int64_t(a->out_latency / kRate * 1e6) : 0;
}

std::uint32_t AAudioEngine::reported_capture_latency() const {
    const auto a = anchor();
    return a ? std::uint32_t(std::lround(a->in_latency)) : 0;
}

std::uint32_t AAudioEngine::reported_playback_latency() const {
    const auto a = anchor();
    return a ? std::uint32_t(std::lround(a->out_latency)) : 0;
}

EngineCore::Links AAudioEngine::links() const {
    Links l;
    if (in_) l.mic = 1, l.mic_port = "mic " + std::to_string(AAudioStream_getDeviceId(in_.get()));
    if (out_) l.outputs = 1, l.output_port = "out " + std::to_string(AAudioStream_getDeviceId(out_.get()));
    return l;
}

bool AAudioEngine::reconnect() {
    if (broken_.load(std::memory_order_acquire) || !out_) {
        stop();
        start();  // if not now, again in a second
    }
    update_anchor();
    return std::exchange(midi_lost_, false);
}

void AAudioEngine::add_midi(int id, AMidiDevice* device) {
    remove_midi(id);
    MidiIn m{device, {}};
    for (int i = 0; i < int(AMidiDevice_getNumOutputPorts(device)); ++i)  // "output" of the device, into the phone
        if (AMidiOutputPort* p = nullptr; AMidiOutputPort_open(device, i, &p) == AMEDIA_OK) m.ports.push_back(p);
    midi_in_[id] = std::move(m);
}

void AAudioEngine::remove_midi(int id) {
    const auto it = midi_in_.find(id);
    if (it == midi_in_.end()) return;
    for (auto* p : it->second.ports) AMidiOutputPort_close(p);
    AMidiDevice_release(it->second.device);
    midi_in_.erase(it);
    midi_lost_ = true;
}

void AAudioEngine::poll_midi() {
    const auto a = anchor();
    for (const auto& [id, m] : midi_in_)
        for (auto* port : m.ports) {
            std::uint8_t buf[256];
            std::int32_t op;
            std::size_t size;
            std::int64_t at_ns;
            while (AMidiOutputPort_receive(port, &op, buf, sizeof buf, &size, &at_ns) == 1) {
                if (op != AMIDI_OPCODE_DATA) continue;
                // The sample at the engine's port when the key went down.
                const double s = a ? a->played + a->out_latency + double(at_ns - a->at_ns) * 1e-9 * kRate : double(clock());
                const auto sample = std::uint64_t(std::max(0.0, s));
                for (std::size_t i = 0; i < size;) {  // a block may hold several messages
                    const std::uint8_t status = buf[i];
                    const std::size_t len = status >= 0x80 && status < 0xF0 ? ((status & 0xE0) == 0xC0 ? 2 : 3) : 1;
                    if (len > 1 && i + len <= size) push_midi({sample, status, buf[i + 1], std::uint8_t(len == 3 ? buf[i + 2] : 0)});
                    i += len;
                }
            }
        }
}

std::string AAudioEngine::describe() const {
    const auto one = [](AAudioStream* s) {
        if (!s) return std::string("none");
        return std::to_string(AAudioStream_getSampleRate(s)) + " Hz, burst " + std::to_string(AAudioStream_getFramesPerBurst(s)) + ", buffer " +
               std::to_string(AAudioStream_getBufferSizeInFrames(s)) + (AAudioStream_getSharingMode(s) == AAUDIO_SHARING_MODE_EXCLUSIVE ? ", exclusive" : ", shared") +
               (AAudioStream_getPerformanceMode(s) == AAUDIO_PERFORMANCE_MODE_LOW_LATENCY ? ", low latency" : ", NOT low latency") + ", dropouts " +
               std::to_string(AAudioStream_getXRunCount(s));
    };
    const auto ms = [](std::uint32_t samples) { return samples ? std::to_string(samples * 1000 / kRate) + " ms" : std::string("unknown"); };
    return "out: " + one(out_.get()) + ", delay " + ms(reported_playback_latency()) + "; mic: " + one(in_.get()) + ", delay " + ms(reported_capture_latency()) + ", missed " + std::to_string(mic_missed_.load(std::memory_order_relaxed)) +
           "; speaker paused " + std::to_string(speaker_paused_.load(std::memory_order_relaxed));
}

}  // namespace f0craft::audio
