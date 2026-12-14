#include "audio/jack_engine.hpp"

#include <jack/midiport.h>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <numbers>
#include <stdexcept>
#include <thread>

namespace f0craft::audio {

namespace {

void connect_first(jack_client_t* c, const char* type, unsigned long flags, int count, const char* ours[]) {
    const char** ports = jack_get_ports(c, nullptr, type, flags | JackPortIsPhysical);
    if (!ports) return;
    for (int i = 0; i < count && ports[i]; ++i) {
        if (flags & JackPortIsOutput) jack_connect(c, ports[i], ours[i]);
        else jack_connect(c, ours[i], ports[i]);
    }
    jack_free(ports);
}

std::int64_t realtime_us() {
    timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return std::int64_t(ts.tv_sec) * 1'000'000 + ts.tv_nsec / 1000;
}

}  // namespace

JackEngine::JackEngine(Options opt) : opt_(opt) {
    // Ask PipeWire for a 256-sample quantum (5.33 ms) unless the user already chose one. The
    // graph runs at the smallest latency any node requests, within the server's min/max.
    setenv("PIPEWIRE_LATENCY", "256/48000", 0);
    jack_status_t status;
    client_ = jack_client_open(opt.name.c_str(), JackNoStartServer, &status);
    if (!client_) throw std::runtime_error("cannot connect to JACK/PipeWire (status " + std::to_string(status) + ")");
    sample_rate_ = jack_get_sample_rate(client_);
    guard_ = OutputGuard(sample_rate_);
    buffer_size_ = jack_get_buffer_size(client_);
    if (buffer_size_ > kMaxBlock) throw std::runtime_error("JACK period larger than kMaxBlock");

    for (std::uint32_t i = 0; i < kBurstLen; ++i) {
        const double w = 0.5 - 0.5 * std::cos(2 * std::numbers::pi * i / (kBurstLen - 1));
        burst_[i] = float(0.5 * w * std::sin(2 * std::numbers::pi * 1000.0 * i / sample_rate_));
    }

    mic_ = jack_port_register(client_, "mic", JACK_DEFAULT_AUDIO_TYPE, JackPortIsInput, 0);
    out_l_ = jack_port_register(client_, "out_L", JACK_DEFAULT_AUDIO_TYPE, JackPortIsOutput, 0);
    out_r_ = jack_port_register(client_, "out_R", JACK_DEFAULT_AUDIO_TYPE, JackPortIsOutput, 0);
    midi_in_ = jack_port_register(client_, "midi_in", JACK_DEFAULT_MIDI_TYPE, JackPortIsInput, 0);
    if (!mic_ || !out_l_ || !out_r_ || !midi_in_) throw std::runtime_error("cannot register JACK ports");
    jack_set_process_callback(client_, &JackEngine::process_cb, this);
    if (jack_activate(client_)) throw std::runtime_error("cannot activate JACK client");

    if (!opt.input_port.empty() && jack_connect(client_, opt.input_port.c_str(), jack_port_name(mic_)))
        throw std::runtime_error("cannot connect " + opt.input_port + " to the mic input");
    reconnect();
}

void JackEngine::reconnect() {
    const char* mic[] = {jack_port_name(mic_)};
    const char* outs[] = {jack_port_name(out_l_), jack_port_name(out_r_)};
    if (!jack_port_connected(mic_)) {
        if (!opt_.input_port.empty()) jack_connect(client_, opt_.input_port.c_str(), mic[0]);
        else if (opt_.connect_audio) connect_first(client_, JACK_DEFAULT_AUDIO_TYPE, JackPortIsOutput, 1, mic);
    }
    if (opt_.connect_audio && !jack_port_connected(out_l_) && !jack_port_connected(out_r_)) {
        if (opt_.output_device.empty()) connect_first(client_, JACK_DEFAULT_AUDIO_TYPE, JackPortIsInput, 2, outs);
        else
            for (const auto& d : devices(false))
                if (d.name == opt_.output_device && !d.ports.empty()) {  // a mono device gets both sides
                    jack_connect(client_, outs[0], d.ports[0].c_str());
                    jack_connect(client_, outs[1], d.ports[d.ports.size() > 1 ? 1 : 0].c_str());
                }
    }
    if (opt_.connect_midi) {  // every physical MIDI source, including ones plugged in later
        if (const char** ports = jack_get_ports(client_, nullptr, JACK_DEFAULT_MIDI_TYPE, JackPortIsOutput | JackPortIsPhysical)) {
            for (int i = 0; ports[i]; ++i)
                if (!jack_port_connected_to(midi_in_, ports[i])) jack_connect(client_, ports[i], jack_port_name(midi_in_));
            jack_free(ports);
        }
    }
}

std::vector<JackEngine::Device> JackEngine::devices(bool capture) const {
    std::vector<Device> out;
    const char** ports = jack_get_ports(client_, nullptr, JACK_DEFAULT_AUDIO_TYPE,
                                        (capture ? JackPortIsOutput : JackPortIsInput) | JackPortIsPhysical);
    if (!ports) return out;
    for (int i = 0; ports[i]; ++i) {
        const std::string port = ports[i], name = port.substr(0, port.find(':'));
        if (out.empty() || out.back().name != name) out.push_back({name, {}});
        out.back().ports.push_back(port);
    }
    jack_free(ports);
    return out;
}

void JackEngine::use_audio(const std::string& input_port, const std::string& output_device) {
    if (input_port != opt_.input_port) jack_port_disconnect(client_, mic_);
    if (output_device != opt_.output_device) jack_port_disconnect(client_, out_l_), jack_port_disconnect(client_, out_r_);
    opt_.input_port = input_port, opt_.output_device = output_device;
    reconnect();
}

JackEngine::Links JackEngine::links() const {
    Links l;
    l.mic = jack_port_connected(mic_), l.outputs = jack_port_connected(out_l_);
    auto first = [](jack_port_t* p) {
        const char** c = jack_port_get_connections(p);
        if (!c) return std::string{};
        std::string name = c[0];
        jack_free(c);
        return name;
    };
    l.mic_port = first(mic_), l.output_port = first(out_l_);
    return l;
}

JackEngine::~JackEngine() {
    if (client_) {
        jack_deactivate(client_);
        jack_client_close(client_);
    }
}

std::int64_t JackEngine::sample_to_epoch_us(std::uint64_t s) const {
    if (!started_.load(std::memory_order_acquire)) return 0;
    // jack time and CLOCK_REALTIME read back to back give the offset between the two clocks.
    const std::int64_t offset = realtime_us() - std::int64_t(jack_get_time());
    const auto frame = jack_nframes_t(frame_base_.load(std::memory_order_acquire) + std::uint32_t(s));
    return std::int64_t(jack_frames_to_time(client_, frame)) + offset;
}

std::uint32_t JackEngine::reported_capture_latency() const {
    jack_latency_range_t r;
    jack_port_get_latency_range(mic_, JackCaptureLatency, &r);
    return r.max;
}

std::string JackEngine::input_device() const {
    const char** c = jack_port_get_connections(mic_);
    if (!c) return {};
    std::string name = c[0];
    jack_free(c);
    return name;
}

std::uint32_t JackEngine::reported_playback_latency() const {
    jack_latency_range_t r;
    jack_port_get_latency_range(out_l_, JackPlaybackLatency, &r);
    return r.max;
}

void JackEngine::start_jam(JamParams p) {
    stop_jam();
    jam_ = std::move(p);
    unmute_.store(true, std::memory_order_release);  // a new jam gets a fresh output guard
    playing_.store(true, std::memory_order_release);
}

void JackEngine::stop_jam() {
    if (!playing_.exchange(false, std::memory_order_acq_rel)) return;
    // The callback may be mid-period with the old jam_: wait until two periods have passed.
    const auto until = clock() + 2 * buffer_size_;
    while (clock() < until) std::this_thread::sleep_for(std::chrono::milliseconds(1));
}

double JackEngine::song_time(std::uint64_t s) const noexcept {
    if (!playing() || s < jam_.start_sample) return -1;
    const auto len = jam_.loop_end - jam_.loop_start;
    const auto rel = s - jam_.start_sample;
    return double(jam_.loop_start + (jam_.loop ? rel % len : std::min(rel, len))) / sample_rate_ * jam_.rate;
}

int JackEngine::process(jack_nframes_t n) noexcept {
    // Master sample clock: advances by the driver's frame counter, so an xrun skips samples
    // rather than shifting everything after it. A step backwards or of more than a second is
    // a driver switch (PipeWire moves the node when ports are connected): continue by one period.
    const std::uint32_t frame = jack_last_frame_time(client_);
    std::uint64_t t0 = 0;
    if (started_.load(std::memory_order_relaxed)) {
        const std::uint32_t d = frame - last_frame_;  // mod 2^32: survives the counter wrapping
        t0 = last_t0_ + (d >= last_n_ && d <= sample_rate_ ? d : last_n_);
    }
    last_frame_ = frame, last_n_ = n, last_t0_ = t0;
    frame_base_.store(frame - std::uint32_t(t0), std::memory_order_release);
    started_.store(true, std::memory_order_release);

    // Mic -> DSP worker.
    const auto* in = static_cast<const float*>(jack_port_get_buffer(mic_, n));
    InputBlock blk;  // on the stack: 4 KB, fine for the RT thread
    blk.first_sample = t0;
    blk.n = n;
    std::memcpy(blk.s, in, n * sizeof(float));
    float peak = input_peak_.load(std::memory_order_relaxed);  // a reader's reset may lose one period: harmless
    for (jack_nframes_t i = 0; i < n; ++i) peak = std::max(peak, std::abs(in[i]));
    input_peak_.store(peak, std::memory_order_relaxed);
    if (!input.push(blk)) input_drops_.fetch_add(1, std::memory_order_relaxed);

    // MIDI -> control thread, stamped with the sample it arrived at.
    void* mb = jack_port_get_buffer(midi_in_, n);
    const auto count = jack_midi_get_event_count(mb);
    for (std::uint32_t i = 0; i < count; ++i) {
        jack_midi_event_t ev;
        if (jack_midi_event_get(&ev, mb, i) || ev.size < 2 || ev.size > 3) continue;  // skip sysex etc.
        MidiEvent m{t0 + ev.time, ev.buffer[0], ev.buffer[1], std::uint8_t(ev.size == 3 ? ev.buffer[2] : 0)};
        if (!midi.push(m)) midi_drops_.fetch_add(1, std::memory_order_relaxed);
    }

    auto* l = static_cast<float*>(jack_port_get_buffer(out_l_, n));
    auto* r = static_cast<float*>(jack_port_get_buffer(out_r_, n));
    std::memset(l, 0, n * sizeof(float));
    std::memset(r, 0, n * sizeof(float));
    if (playing_.load(std::memory_order_acquire)) render_jam(t0, l, r, n);

    const auto b = burst_at_.load(std::memory_order_acquire);
    if (b != UINT64_MAX && b < t0 + n && b + kBurstLen > t0) {
        for (jack_nframes_t i = 0; i < n; ++i) {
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
    return 0;
}

void JackEngine::render_jam(std::uint64_t t0, float* l, float* r, jack_nframes_t n) noexcept {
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
    for (jack_nframes_t i = 0; i < n; ++i) {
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
                const float c = 0.3f * float(std::sin(2 * std::numbers::pi * 1500.0 * k / sample_rate_)) *
                                float(1.0 - k / click_len);
                l[i] += c;
                r[i] += c;
            }
        }
    }
}

}  // namespace f0craft::audio
