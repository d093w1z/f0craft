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
    set_rate(jack_get_sample_rate(client_));
    buffer_size_ = jack_get_buffer_size(client_);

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

std::uint32_t JackEngine::reported_playback_latency() const {
    jack_latency_range_t r;
    jack_port_get_latency_range(out_l_, JackPlaybackLatency, &r);
    return r.max;
}

int JackEngine::process(jack_nframes_t n) noexcept {
    // Master sample clock: advances by the driver's frame counter, so an xrun skips samples
    // rather than shifting everything after it. A step backwards or of more than a second is
    // a driver switch (PipeWire moves the node when ports are connected): continue by one period.
    const std::uint32_t frame = jack_last_frame_time(client_);
    std::uint64_t t0 = 0, lost = 0;
    if (started_.load(std::memory_order_relaxed)) {
        const std::uint32_t d = frame - last_frame_;  // mod 2^32: survives the counter wrapping
        const bool same_driver = d >= last_n_ && d <= sample_rate_;
        t0 = last_t0_ + (same_driver ? d : last_n_);
        if (same_driver) lost = d - last_n_;
    }
    last_frame_ = frame, last_n_ = n, last_t0_ = t0;
    frame_base_.store(frame - std::uint32_t(t0), std::memory_order_release);
    started_.store(true, std::memory_order_release);

    begin(n, lost);
    void* mb = jack_port_get_buffer(midi_in_, n);
    const auto count = jack_midi_get_event_count(mb);
    for (std::uint32_t i = 0; i < count; ++i) {
        jack_midi_event_t ev;
        if (jack_midi_event_get(&ev, mb, i) || ev.size < 2 || ev.size > 3) continue;  // skip sysex etc.
        push_midi({t0 + ev.time, ev.buffer[0], ev.buffer[1], std::uint8_t(ev.size == 3 ? ev.buffer[2] : 0)});
    }
    run(t0, static_cast<const float*>(jack_port_get_buffer(mic_, n)), static_cast<float*>(jack_port_get_buffer(out_l_, n)),
        static_cast<float*>(jack_port_get_buffer(out_r_, n)), n);
    return 0;
}

}  // namespace f0craft::audio
