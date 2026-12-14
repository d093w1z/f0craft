// Stimulus tool for the Phase 4 gate. Each mode prints one JSON line per stimulus with the
// CLOCK_REALTIME time it entered the system, so the harness can compare against the UI's
// paint times (same clock, same machine).
//
//   jam_probe delay SAMPLES             JACK pass-through with a known delay (calibration check)
//   jam_probe midi COUNT INTERVAL_MS    note-ons/offs from an ALSA sequencer port, like a USB keyboard
//   jam_probe tone COUNT INTERVAL_MS    harmonica-like tones into f0craft-rt:mic
//
// Ports are wired to f0craft-rt by name ($F0CRAFT_RT_NAME, default f0craft-rt); start the engine first.
#include <alsa/asoundlib.h>
#include <jack/jack.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <numbers>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

volatile std::sig_atomic_t g_stop = 0;

std::int64_t realtime_us() {
    timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return std::int64_t(ts.tv_sec) * 1'000'000 + ts.tv_nsec / 1000;
}

jack_client_t* open_jack(const char* name) {
    jack_client_t* c = jack_client_open(name, JackNoStartServer, nullptr);
    if (!c) throw std::runtime_error("cannot connect to JACK/PipeWire");
    return c;
}

std::string rt(const char* port) {
    const char* name = std::getenv("F0CRAFT_RT_NAME");
    return std::string(name && *name ? name : "f0craft-rt") + ":" + port;
}

// One of this client's own ports, under the name JACK actually gave it (a second probe
// running at the same time gets a suffixed name).
std::string own(jack_client_t* c, const char* port) { return std::string(jack_get_client_name(c)) + ":" + port; }

void must_connect(jack_client_t* c, const std::string& from, const std::string& to) {
    if (int e = jack_connect(c, from.c_str(), to.c_str()); e && e != EEXIST)
        throw std::runtime_error("cannot connect " + from + " -> " + to);
}

// --- delay: out[n] = in[n - D] ---------------------------------------------------------------

struct Delay {
    jack_client_t* c;
    jack_port_t *in, *out;
    std::vector<float> ring;
    std::size_t pos = 0, d;
};

int delay_cb(jack_nframes_t n, void* arg) {
    auto& s = *static_cast<Delay*>(arg);
    const auto* in = static_cast<const float*>(jack_port_get_buffer(s.in, n));
    auto* out = static_cast<float*>(jack_port_get_buffer(s.out, n));
    for (jack_nframes_t i = 0; i < n; ++i) {
        s.ring[s.pos] = in[i];
        out[i] = s.ring[(s.pos + s.ring.size() - s.d) % s.ring.size()];
        s.pos = (s.pos + 1) % s.ring.size();
    }
    return 0;
}

void run_delay(std::size_t d) {
    Delay s{open_jack("f0craft-delay"), nullptr, nullptr, std::vector<float>(d + 1, 0.0f), 0, d};
    s.in = jack_port_register(s.c, "in", JACK_DEFAULT_AUDIO_TYPE, JackPortIsInput, 0);
    s.out = jack_port_register(s.c, "out", JACK_DEFAULT_AUDIO_TYPE, JackPortIsOutput, 0);
    jack_set_process_callback(s.c, delay_cb, &s);
    jack_activate(s.c);
    must_connect(s.c, rt("out_L"), own(s.c, "in"));
    must_connect(s.c, own(s.c, "out"), rt("mic"));
    std::printf("{\"kind\":\"delay\",\"samples\":%zu}\n", d);
    std::fflush(stdout);
    while (!g_stop) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    jack_client_close(s.c);
}

// --- midi: ALSA sequencer, bridged into JACK by PipeWire like a hardware keyboard ------------

void run_midi(int count, int interval_ms) {
    snd_seq_t* seq;
    if (snd_seq_open(&seq, "default", SND_SEQ_OPEN_OUTPUT, 0) < 0) throw std::runtime_error("cannot open ALSA sequencer");
    snd_seq_set_client_name(seq, "f0craft-probe");
    const int port = snd_seq_create_simple_port(seq, "out", SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ,
                                                SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION);
    // PipeWire's MIDI bridge exposes the new sequencer port as a JACK port; find and wire it.
    jack_client_t* jc = open_jack("f0craft-probe-wiring");
    std::string bridged;
    for (int tries = 0; tries < 50 && bridged.empty(); ++tries) {
        if (const char** ports = jack_get_ports(jc, "f0craft-probe", JACK_DEFAULT_MIDI_TYPE, JackPortIsOutput)) {
            bridged = ports[0];
            jack_free(ports);
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
    if (bridged.empty()) throw std::runtime_error("PipeWire did not expose the f0craft-probe MIDI port to JACK");
    must_connect(jc, bridged, rt("midi_in"));
    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    auto send = [&](int note, int vel) {
        snd_seq_event_t ev;
        snd_seq_ev_clear(&ev);
        snd_seq_ev_set_source(&ev, port);
        snd_seq_ev_set_subs(&ev);
        snd_seq_ev_set_direct(&ev);
        if (vel) snd_seq_ev_set_noteon(&ev, 0, note, vel);
        else snd_seq_ev_set_noteoff(&ev, 0, note, 0);
        const auto t = realtime_us();
        snd_seq_event_output_direct(seq, &ev);
        return t;
    };
    for (int i = 0; i < count && !g_stop; ++i) {
        const int note = 48 + (i * 7) % 36;  // walk the keyboard so consecutive notes differ
        const auto t = send(note, 100);
        std::printf("{\"kind\":\"midi\",\"note\":%d,\"sent_epoch_ms\":%.3f}\n", note, t / 1000.0);
        std::fflush(stdout);
        std::this_thread::sleep_for(std::chrono::milliseconds(interval_ms / 2));
        send(note, 0);
        std::this_thread::sleep_for(std::chrono::milliseconds(interval_ms - interval_ms / 2));
    }
    jack_client_close(jc);
    snd_seq_close(seq);
}

// --- tone: harmonica-like notes into the engine's mic input ----------------------------------

constexpr int kMaxTones = 512;

struct Tone {
    jack_client_t* c;
    jack_port_t* out;
    double sr;
    int count, interval, len;            // samples
    std::array<int, kMaxTones> midi{};
    std::array<std::atomic<std::uint32_t>, kMaxTones> onset_frame{};  // JACK frame of each first sample
    std::uint64_t pos = 0;
    std::atomic<bool> armed{false}, done{false};  // armed once wired to the engine
};

int tone_cb(jack_nframes_t n, void* arg) {
    auto& s = *static_cast<Tone*>(arg);
    auto* out = static_cast<float*>(jack_port_get_buffer(s.out, n));
    const auto frame = jack_last_frame_time(s.c);
    if (!s.armed) {
        std::memset(out, 0, n * sizeof(float));
        return 0;
    }
    for (jack_nframes_t i = 0; i < n; ++i, ++s.pos) {
        const auto k = int(s.pos / std::uint64_t(s.interval)), j = int(s.pos % std::uint64_t(s.interval));
        out[i] = 0;
        if (k >= s.count) {
            s.done = true;
            continue;
        }
        if (j == 0) s.onset_frame[k] = frame + i;
        if (j < s.len) {
            const double f = 440.0 * std::exp2((s.midi[k] - 69) / 12.0), t = j / s.sr;
            const double env = std::min({1.0, j / (0.01 * s.sr), (s.len - j) / (0.03 * s.sr)});  // 10 ms attack
            double y = 0;
            for (int h = 1; h <= 5; ++h) y += std::sin(2 * std::numbers::pi * f * h * t) / (h * h);
            out[i] = float(0.25 * env * y);
        }
    }
    return 0;
}

void run_tone(int count, int interval_ms) {
    if (count > kMaxTones) throw std::runtime_error("too many tones");
    auto s = std::make_unique<Tone>();
    s->c = open_jack("f0craft-tone");
    s->sr = jack_get_sample_rate(s->c);
    s->count = count;
    s->interval = int(interval_ms * s->sr / 1000);
    s->len = int(s->interval * 0.6);
    const int c_harp[] = {60, 62, 64, 65, 67, 69, 71, 72, 74, 76, 77, 79, 81, 84};  // naturals in range
    for (int i = 0; i < count; ++i) s->midi[i] = c_harp[(i * 5) % 14];
    s->out = jack_port_register(s->c, "out", JACK_DEFAULT_AUDIO_TYPE, JackPortIsOutput, 0);
    jack_set_process_callback(s->c, tone_cb, s.get());
    jack_activate(s->c);
    must_connect(s->c, own(s->c, "out"), rt("mic"));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));  // let the graph settle
    s->armed = true;
    while (!s->done && !g_stop) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const std::int64_t offset = realtime_us() - std::int64_t(jack_get_time());
    for (int i = 0; i < count; ++i) {
        const auto us = std::int64_t(jack_frames_to_time(s->c, s->onset_frame[i])) + offset;
        std::printf("{\"kind\":\"pitch\",\"midi\":%d,\"onset_epoch_ms\":%.3f}\n", s->midi[i], us / 1000.0);
    }
    std::fflush(stdout);
    jack_client_close(s->c);
}

}  // namespace

int main(int argc, char** argv) try {
    std::signal(SIGINT, [](int) { g_stop = 1; });
    std::signal(SIGTERM, [](int) { g_stop = 1; });
    const std::string mode = argc > 1 ? argv[1] : "";
    if (mode == "delay" && argc == 3) run_delay(std::stoul(argv[2]));
    else if (mode == "midi" && argc == 4) run_midi(std::stoi(argv[2]), std::stoi(argv[3]));
    else if (mode == "tone" && argc == 4) run_tone(std::stoi(argv[2]), std::stoi(argv[3]));
    else throw std::runtime_error("usage: jam_probe delay SAMPLES | midi COUNT INTERVAL_MS | tone COUNT INTERVAL_MS");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "jam_probe: %s\n", e.what());
    return 1;
}
