// f0craft-rt: the live engine on Linux (spec §3.1). Three threads:
//   1. JACK process callback (audio/jack_engine.hpp): sample clock, mic/MIDI in, playback out.
//   2. DSP worker (session/live_session.hpp): pitch, chords and the latency calibrator.
//   3. IPC (main thread): WebSocket server, telemetry, commands, jam transport.
//
//   f0craft-rt [--port 9001] [--name f0craft-rt] [--input JACK_PORT] [--no-connect] [--instrument harmonica] [--key C]
//              [--takes FOLDER]
//
// Takes wait in FOLDER until the interface has saved them (session/take_box.hpp). If the audio
// server restarts, the engine starts itself again and waits for it.
#include "audio/jack_engine.hpp"
#include "net/ws_server.hpp"
#include "session/live_session.hpp"

#include <aubio/aubio.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace f0craft;

namespace {

volatile std::sig_atomic_t g_stop = 0;

std::vector<float> load_stereo(const std::string& path, std::uint32_t sr) {
    aubio_source_t* src = new_aubio_source(path.c_str(), sr, 1024);
    if (!src) throw std::runtime_error("cannot open " + path);
    const auto ch = aubio_source_get_channels(src);
    fmat_t* buf = new_fmat(ch, 1024);
    std::vector<float> out;
    uint_t read = 0;
    do {
        aubio_source_do_multi(src, buf, &read);
        for (uint_t i = 0; i < read; ++i) {
            out.push_back(buf->data[0][i]);
            out.push_back(buf->data[ch > 1 ? 1 : 0][i]);
        }
    } while (read == 1024);
    del_fmat(buf);
    del_aubio_source(src);
    return out;
}

struct Args {
    std::uint16_t port = 9001;
    audio::JackEngine::Options eng;
    std::string instrument = "harmonica";
    std::string key = "C";
    std::string takes;  // "" = keep unsaved takes in memory only
};

Args parse(int argc, char** argv) {
    Args a;
    for (int i = 1; i < argc; ++i) {
        const std::string s = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) throw std::runtime_error(s + " needs a value");
            return argv[++i];
        };
        if (s == "--port") a.port = std::uint16_t(std::stoi(next()));
        else if (s == "--name") a.eng.name = next();  // JACK client name; tests run beside a live engine
        else if (s == "--input") a.eng.input_port = next();
        else if (s == "--no-connect") a.eng.connect_audio = false;  // tests wire their own ports
        else if (s == "--key") a.key = next();
        else if (s == "--instrument") a.instrument = next();
        else if (s == "--takes") a.takes = next();
        else throw std::runtime_error(
            "usage: f0craft-rt [--port 9001] [--name f0craft-rt] [--input JACK_PORT] [--no-connect] [--instrument harmonica] [--key C] [--takes FOLDER]");
    }
    return a;
}

constexpr const char* kRestarted = "F0CRAFT_RT_RESTARTED";

// The engine, or after a restart of our own making, the engine once the audio server is back.
std::unique_ptr<audio::JackEngine> open_engine(const audio::JackEngine::Options& opt) {
    while (true) {
        try {
            return std::make_unique<audio::JackEngine>(opt);  // large inline queues: heap, not stack
        } catch (const std::exception&) {
            if (!std::getenv(kRestarted)) throw;
            if (g_stop) return nullptr;
            std::this_thread::sleep_for(std::chrono::seconds(1));
        }
    }
}

}  // namespace

int main(int argc, char** argv) try {
    const auto args = parse(argc, argv);
    mlockall(MCL_CURRENT | MCL_FUTURE);  // best effort: no page faults in the callback
    std::signal(SIGINT, [](int) { g_stop = 1; });
    std::signal(SIGTERM, [](int) { g_stop = 1; });
    std::signal(SIGHUP, [](int) { g_stop = 1; });  // the terminal was closed
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, nullptr);  // blocked over a restart of our own

    net::WsServer ws(args.port);  // first: a second engine stops here, before it touches the audio
    auto eng = open_engine(args.eng);
    if (!eng) return 0;
    std::cerr << "f0craft-rt: " << eng->sample_rate() << " Hz, period " << eng->buffer_size() << ", ws://127.0.0.1:" << args.port
              << "/stream\n";
    {
        session::LiveSession live(*eng, {.instrument = args.instrument, .key = args.key, .takes = args.takes},
                                  [&](const std::string& json) { ws.broadcast(json); }, load_stereo);
        while (!g_stop && eng->alive()) {
            ws.poll(1, [&](std::string_view text) { live.command(text); });
            live.tick(ws.clients() > 0);
        }
        live.finish();  // stopped in the middle of a jam: its take waits for the interface
        ws.poll(50, [](std::string_view) {});
    }
    if (!eng->alive() && !g_stop) {
        std::cerr << "f0craft-rt: the audio system went away. Starting again when it is back.\n";
        setenv(kRestarted, "1", 1);
        // A stop arriving from here on waits for the new process, which obeys it.
        sigset_t term;
        sigemptyset(&term);
        for (int sig : {SIGINT, SIGTERM, SIGHUP}) sigaddset(&term, sig);
        sigprocmask(SIG_BLOCK, &term, nullptr);
        if (g_stop) return 0;
        execv("/proc/self/exe", argv);  // sockets close on exec
        throw std::runtime_error(std::string("could not restart: ") + std::strerror(errno));
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << "f0craft-rt: " << e.what() << '\n';
    return 1;
}
