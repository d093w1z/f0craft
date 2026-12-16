// Stands in for hardware in the P13 gate: a JACK client whose ports are marked physical, so
// f0craft-rt wires them up by itself. Ending the process is pulling the plug.
//
//   fake_device NAME audio DELAY [quiet]   headset: the mic hears the speakers DELAY samples
//                                          later and, unless quiet, a C major scale, 2 notes a second
//   fake_device NAME midi                  keyboard: middle C to C6, 2 notes a second, 0.4 s each
//
// Prints nothing. Run it only on a PipeWire of its own (see test_reliability_gate.py).
#include <jack/jack.h>
#include <jack/midiport.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <numbers>
#include <string>
#include <thread>
#include <vector>

namespace {

volatile std::sig_atomic_t g_stop = 0;
constexpr int kScale[8] = {60, 62, 64, 65, 67, 69, 71, 72};

struct Device {
    jack_port_t *cap = nullptr, *l = nullptr, *r = nullptr, *midi = nullptr;
    std::vector<float> line;  // delay line
    std::size_t at = 0;
    std::uint64_t n = 0;
    double phase = 0;
    bool quiet = false;
    int held = -1;
};

int process(jack_nframes_t frames, void* arg) {
    auto& d = *static_cast<Device*>(arg);
    if (d.cap) {
        auto* out = static_cast<float*>(jack_port_get_buffer(d.cap, frames));
        const auto* in = static_cast<const float*>(jack_port_get_buffer(d.l, frames));
        for (jack_nframes_t i = 0; i < frames; ++i) {
            const auto t = d.n + i;
            const double in_note = double(t % 24000) / 48000.0;
            const double f = 440.0 * std::pow(2.0, (kScale[t / 24000 % 8] - 69) / 12.0);
            d.phase += 2 * std::numbers::pi * f / 48000.0;
            const double env = d.quiet || in_note > 0.4 ? 0.0 : std::min(1.0, in_note / 0.01) * std::min(1.0, (0.4 - in_note) / 0.02);
            const float tone = float(0.2 * env * (std::sin(d.phase) + 0.5 * std::sin(2 * d.phase) + 0.25 * std::sin(3 * d.phase)));
            out[i] = d.line[d.at] + tone;
            d.line[d.at] = in[i];
            d.at = (d.at + 1) % d.line.size();
        }
    }
    if (d.midi) {
        void* buf = jack_port_get_buffer(d.midi, frames);
        jack_midi_clear_buffer(buf);
        for (jack_nframes_t i = 0; i < frames; ++i) {
            const auto t = d.n + i;
            const int note = kScale[t / 24000 % 8];
            if (t % 24000 == 0) {
                const jack_midi_data_t on[3] = {0x90, jack_midi_data_t(note), 90};
                jack_midi_event_write(buf, i, on, 3);
            } else if (t % 24000 == 19200) {
                const jack_midi_data_t off[3] = {0x80, jack_midi_data_t(note), 0};
                jack_midi_event_write(buf, i, off, 3);
            }
        }
    }
    d.n += frames;
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) return std::fprintf(stderr, "usage: fake_device NAME audio DELAY [quiet] | NAME midi\n"), 2;
    std::signal(SIGTERM, [](int) { g_stop = 1; });
    jack_client_t* c = jack_client_open(argv[1], jack_options_t(JackNoStartServer | JackUseExactName), nullptr);
    if (!c) return std::fprintf(stderr, "fake_device: no JACK\n"), 1;
    Device d;
    if (std::strcmp(argv[2], "audio") == 0) {
        d.line.assign(argc > 3 ? std::size_t(std::atoi(argv[3])) : 4800, 0.0f);
        d.quiet = argc > 4;
        d.cap = jack_port_register(c, "capture_MONO", JACK_DEFAULT_AUDIO_TYPE, JackPortIsOutput | JackPortIsPhysical | JackPortIsTerminal, 0);
        d.l = jack_port_register(c, "playback_FL", JACK_DEFAULT_AUDIO_TYPE, JackPortIsInput | JackPortIsPhysical | JackPortIsTerminal, 0);
        d.r = jack_port_register(c, "playback_FR", JACK_DEFAULT_AUDIO_TYPE, JackPortIsInput | JackPortIsPhysical | JackPortIsTerminal, 0);
    } else {
        d.midi = jack_port_register(c, "keys", JACK_DEFAULT_MIDI_TYPE, JackPortIsOutput | JackPortIsPhysical | JackPortIsTerminal, 0);
    }
    jack_set_process_callback(c, process, &d);
    if (jack_activate(c)) return 1;
    while (!g_stop) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    jack_client_close(c);
}
