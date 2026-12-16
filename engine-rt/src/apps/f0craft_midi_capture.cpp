// f0craft-midi-capture: headless USB MIDI capture to a UMDS v1.0 take (.f0c).
//
//   f0craft-midi-capture --list
//   f0craft-midi-capture [--source CLIENT:PORT]... [--seconds N] [--out take.f0c]
//                        [--bend-range SEMITONES] [--title TEXT]
//
// Without --source, every hardware MIDI port is subscribed. Ctrl-C ends the take.
#include "midi/alsa_midi_capture.hpp"
#include "midi/take_builder.hpp"

#include <sys/mman.h>

#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <memory>
#include <thread>

using namespace f0craft::midi;

static volatile std::sig_atomic_t g_stop = 0;

int main(int argc, char** argv) try {
    bool list = false;
    double seconds = 0, bend_range = 2.0;
    std::string out = "take.f0c", title = "MIDI take";
    std::vector<std::pair<int, int>> sources;
    for (int i = 1; i < argc; ++i) {
        auto arg = [&] { if (++i >= argc) throw std::runtime_error(std::string("missing value for ") + argv[i - 1]); return argv[i]; };
        if (!std::strcmp(argv[i], "--list")) list = true;
        else if (!std::strcmp(argv[i], "--seconds")) seconds = std::stod(arg());
        else if (!std::strcmp(argv[i], "--out")) out = arg();
        else if (!std::strcmp(argv[i], "--title")) title = arg();
        else if (!std::strcmp(argv[i], "--bend-range")) bend_range = std::stod(arg());
        else if (!std::strcmp(argv[i], "--source")) {
            int c, p;
            if (std::sscanf(arg(), "%d:%d", &c, &p) != 2) throw std::runtime_error("--source expects CLIENT:PORT");
            sources.emplace_back(c, p);
        } else throw std::runtime_error(std::string("unknown argument ") + argv[i]);
    }

    auto cap = std::make_unique<AlsaMidiCapture>();
    if (list) {
        for (const auto& s : cap->list_sources())
            std::printf("%3d:%-2d  %-28s %-28s %s\n", s.client, s.port, s.client_name.c_str(), s.port_name.c_str(),
                        s.hardware ? "[hardware]" : "");
        return 0;
    }
    int connected = 0;
    for (auto [c, p] : sources) cap->connect(c, p), ++connected;
    if (sources.empty()) connected = cap->connect_all_hardware();
    if (connected == 0) throw std::runtime_error("no MIDI sources: connect a device or pass --source (see --list)");

    mlockall(MCL_CURRENT | MCL_FUTURE);  // best effort; avoids page faults on the capture thread
    std::signal(SIGINT, [](int) { g_stop = 1; });
    std::signal(SIGTERM, [](int) { g_stop = 1; });

    std::vector<MidiEvent> events;
    events.reserve(1 << 16);
    cap->start();
    std::fprintf(stderr, "capturing from %d source(s)%s; Ctrl-C to stop\n", connected,
                 cap->realtime_priority() ? " (SCHED_FIFO)" : " (no RT priority)");
    const auto t0 = std::chrono::steady_clock::now();
    MidiEvent e;
    while (!g_stop && (seconds <= 0 || std::chrono::steady_clock::now() - t0 < std::chrono::duration<double>(seconds))) {
        while (cap->events().pop(e)) events.push_back(e);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    const auto end = cap->now_samples();
    cap->stop();
    while (cap->events().pop(e)) events.push_back(e);

    TakeOptions opt{.sample_rate = cap->sample_rate(), .origin_sample = 0, .end_sample = end,  // start() zeroes the clock queue
                    .bend_range_semitones = bend_range};
    auto doc = make_take_document(build_take(events, opt), opt, title);
    std::ofstream(out) << nlohmann::json(doc).dump(2) << '\n';
    std::fprintf(stderr, "events=%zu notes=%zu queue_drops=%llu overruns=%llu -> %s\n", events.size(),
                 doc.tracks[0].notes.size(), (unsigned long long)cap->queue_drops(),
                 (unsigned long long)cap->overruns(), out.c_str());
    return cap->queue_drops() + cap->overruns() ? 3 : 0;
} catch (const std::exception& ex) {
    std::fprintf(stderr, "f0craft-midi-capture: %s\n", ex.what());
    return 1;
}
