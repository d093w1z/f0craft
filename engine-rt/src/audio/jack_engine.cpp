#include "audio/jack_engine.hpp"

#include <jack/midiport.h>

#include <algorithm>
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

std::string device_of(const std::string& port) { return port.substr(0, port.find(':')); }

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
    if (!client_) throw std::runtime_error("cannot reach the audio system. Is PipeWire running? (systemctl --user status pipewire; JACK status " + std::to_string(status) + ")");
    sample_rate_ = jack_get_sample_rate(client_);
    guard_ = OutputGuard(sample_rate_);
    buffer_size_ = jack_get_buffer_size(client_);
    period_ = buffer_size_;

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
    jack_on_shutdown(client_, [](void* self) { static_cast<JackEngine*>(self)->dead_.store(true, std::memory_order_release); }, this);
    if (jack_activate(client_)) throw std::runtime_error("cannot activate JACK client");

    if (!opt.input_port.empty() && jack_connect(client_, opt.input_port.c_str(), jack_port_name(mic_)))
        throw std::runtime_error("cannot connect " + opt.input_port + " to the mic input");
    reconnect();
}

std::vector<std::string> JackEngine::physical(const char* type, unsigned long flags) const {
    std::vector<std::string> out;
    const char** ports = jack_get_ports(client_, nullptr, type, flags | JackPortIsPhysical);
    if (!ports) return out;
    for (int i = 0; ports[i]; ++i) out.emplace_back(ports[i]);
    jack_free(ports);
    return out;
}

void JackEngine::wire_outputs(const std::string& device) {
    for (const auto& d : devices(false))
        if (d.name == device) {  // a mono device gets both sides
            jack_connect(client_, jack_port_name(out_l_), d.ports[0].c_str());
            jack_connect(client_, jack_port_name(out_r_), d.ports[d.ports.size() > 1 ? 1 : 0].c_str());
        }
}

bool JackEngine::reconnect() {
    if (!alive()) return false;
    const auto has = [](const std::vector<std::string>& v, const std::string& x) { return std::find(v.begin(), v.end(), x) != v.end(); };
    const auto now = links();

    if (!opt_.input_port.empty()) {
        if (!now.mic) jack_connect(client_, opt_.input_port.c_str(), jack_port_name(mic_));
    } else if (opt_.connect_audio) {
        const auto ports = physical(JACK_DEFAULT_AUDIO_TYPE, JackPortIsOutput);
        if (home_in_.empty() && !ports.empty()) home_in_ = ports[0];
        const bool home = has(ports, home_in_);
        // Back to the device that was away, unless someone has rewired the port by hand.
        if (now.mic && home && !standin_in_.empty() && now.mic_port == standin_in_) jack_port_disconnect(client_, mic_);
        if (!jack_port_connected(mic_) && !ports.empty()) {
            standin_in_ = home ? "" : ports[0];
            jack_connect(client_, (home ? home_in_ : ports[0]).c_str(), jack_port_name(mic_));
        }
    }

    if (opt_.connect_audio) {
        const bool wired = now.outputs || jack_port_connected(out_r_);
        if (!opt_.output_device.empty()) {
            if (!wired) wire_outputs(opt_.output_device);
        } else if (const auto outs = devices(false); !outs.empty()) {
            if (home_out_.empty()) home_out_ = outs[0].name;
            const bool home = std::any_of(outs.begin(), outs.end(), [&](const auto& d) { return d.name == home_out_; });
            if (wired && home && !standin_out_.empty() && device_of(now.output_port) == standin_out_)
                jack_port_disconnect(client_, out_l_), jack_port_disconnect(client_, out_r_);
            if (!jack_port_connected(out_l_) && !jack_port_connected(out_r_)) {
                standin_out_ = home ? "" : outs[0].name;
                wire_outputs(home ? home_out_ : outs[0].name);
            }
        }
    }

    const bool midi_lost = jack_port_connected(midi_in_) < midi_links_;
    if (opt_.connect_midi)  // every physical MIDI source, including ones plugged in later
        for (const auto& p : physical(JACK_DEFAULT_MIDI_TYPE, JackPortIsOutput))
            if (!jack_port_connected_to(midi_in_, p.c_str())) jack_connect(client_, p.c_str(), jack_port_name(midi_in_));
    midi_links_ = jack_port_connected(midi_in_);
    return midi_lost;
}

std::vector<JackEngine::Device> JackEngine::devices(bool capture) const {
    std::vector<Device> out;
    const char** ports = jack_get_ports(client_, nullptr, JACK_DEFAULT_AUDIO_TYPE,
                                        (capture ? JackPortIsOutput : JackPortIsInput) | JackPortIsPhysical);
    if (!ports) return out;
    for (int i = 0; ports[i]; ++i) {
        const std::string port = ports[i], name = device_of(port);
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
    // The callback may be mid-period with the old jam_: wait until two periods have passed. If the
    // clock stands still for a second the audio system is gone or stuck, and no callback is running.
    const auto until = clock() + 2 * period_.load(std::memory_order_relaxed);
    const auto give_up = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    while (alive() && clock() < until && std::chrono::steady_clock::now() < give_up) std::this_thread::sleep_for(std::chrono::milliseconds(1));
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
        const bool same_driver = d >= last_n_ && d <= sample_rate_;
        t0 = last_t0_ + (same_driver ? d : last_n_);
        if (same_driver && d > last_n_) lost_.fetch_add(d - last_n_, std::memory_order_relaxed);
    }
    last_frame_ = frame, last_n_ = n, last_t0_ = t0;
    period_.store(n, std::memory_order_relaxed);
    frame_base_.store(frame - std::uint32_t(t0), std::memory_order_release);
    started_.store(true, std::memory_order_release);

    // Mic -> DSP worker.
    const auto* in = static_cast<const float*>(jack_port_get_buffer(mic_, n));
    float peak = input_peak_.load(std::memory_order_relaxed);  // a reader's reset may lose one period: harmless
    for (jack_nframes_t i = 0; i < n; ++i) peak = std::max(peak, std::abs(in[i]));
    input_peak_.store(peak, std::memory_order_relaxed);
    InputBlock blk;  // on the stack: 4 KB, fine for the RT thread
    for (jack_nframes_t at = 0; at < n; at += blk.n) {
        blk.first_sample = t0 + at;
        blk.n = std::min(n - at, kMaxBlock);
        std::memcpy(blk.s, in + at, blk.n * sizeof(float));
        if (!input.push(blk)) input_drops_.fetch_add(1, std::memory_order_relaxed);
    }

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
