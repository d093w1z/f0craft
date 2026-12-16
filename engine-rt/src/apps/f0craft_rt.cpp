// f0craft-rt: live engine (spec §3.1). Three threads:
//   1. JACK process callback (JackEngine): sample clock, mic/MIDI in, playback/click/burst out.
//   2. DSP worker: pitch tracking + pitch-state classification on the mic stream (+ Richter
//      hole mapping when the instrument is a harmonica), and the loopback latency calibrator.
//   3. IPC (main thread): WebSocket server, 60 Hz telemetry, commands, jam transport.
//
//   f0craft-rt [--port 9001] [--name f0craft-rt] [--input JACK_PORT] [--no-connect] [--instrument harmonica] [--key C]
//              [--takes FOLDER]
//
// Takes wait in FOLDER until the interface has saved them (session/take_box.hpp). If the audio
// server restarts, the engine starts itself again and waits for it.
#include "audio/jack_engine.hpp"
#include "audio/latency_detect.hpp"
#include "dsp/bend_classifier.hpp"
#include "dsp/pitch_tracker.hpp"
#include "dsp/richter.hpp"
#include "net/ws_server.hpp"
#include "session/session_take.hpp"
#include "session/take_box.hpp"

#include <aubio/aubio.h>
#include <nlohmann/json.hpp>
#include <pthread.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstring>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace f0craft;
using nlohmann::json;
using Clock = std::chrono::steady_clock;

namespace {

volatile std::sig_atomic_t g_stop = 0;  // the threads should end
volatile std::sig_atomic_t g_quit = 0;  // someone asked the engine to: don't start again

using PitchOut = session::HarpFrame;

// One chord frame as the DSP worker publishes it, with the live label it led to.
struct ChordOut {
    dsp::ChordFrame frame;  // sample_index on the master clock
    int chord, alternative;
    float confidence, alternative_confidence;
};

struct Calibration {
    std::string state = "uncalibrated";  // uncalibrated | running | done | failed
    std::string source;                  // measured | stored (restored from the API)
    std::int64_t round_trip_samples = 0;
    double spread_ms = 0;
    int detected = 0, attempts = 0;
    std::string error;
};

// Shared between the worker and the IPC thread (neither is RT; a mutex is fine).
struct Shared {
    std::mutex mu;
    Calibration cal;
    std::string instrument = "harmonica";  // keyboard | guitar | harmonica | voice | melodic | chords
    std::string key = "C";                 // harmonica key
    bool inst_changed = false;
    // Guided resolution (spec §3.2): the tab positions the song expects, in song seconds, and the
    // jam's timeline so the worker maps a frame to song time without touching the engine's jam state.
    struct Expect { double start, end; dsp::ReedPosition pos; };
    struct Guide {
        std::vector<Expect> notes;  // sorted by start
        std::uint64_t start_sample = 0, loop_start = 0, len = 1;
        bool loop = false;
        double rate = 1.0;
    } guide;
    bool guide_changed = false;
};

constexpr int kBursts = 5;

bool known_instrument(const std::string& k) {
    return k == "keyboard" || k == "guitar" || k == "harmonica" || k == "voice" || k == "melodic" || k == "chords";
}

// UMDS instrument name of a mic take (core/instruments.py Instrument.name).
std::string instrument_name(const std::string& kind, const std::string& key) {
    if (kind == "harmonica") return "harmonica_diatonic_" + key;
    if (kind == "guitar") return "guitar_standard";
    return kind;
}

constexpr double kCalWindowSec = 0.5;  // longest round trip we look for

class Worker {
public:
    Worker(audio::JackEngine& eng, Shared& sh, rt::SpscQueue<PitchOut, 1024>& out, rt::SpscQueue<ChordOut, 64>& chords)
        : eng_(eng), sh_(sh), out_(out), chords_(chords), tracker_(std::make_unique<dsp::PitchTracker>(dsp::pitch_config("harmonica", eng.sample_rate()))),
          classifier_({.hop_sec = 256.0 / eng.sample_rate()}) {}

    std::atomic<bool> calibrate_request{false}, calibrate_cancel{false};

    void run() {
        std::vector<float> hop;
        hop.reserve(256);
        while (!g_stop) {
            audio::InputBlock b;
            if (!eng_.input.pop(b)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            {
                std::lock_guard lk(sh_.mu);
                if (sh_.inst_changed) {  // not the RT thread: building the tracker may allocate
                    if (sh_.instrument != kind_) {
                        tracker_ = std::make_unique<dsp::PitchTracker>(dsp::pitch_config(sh_.instrument, eng_.sample_rate()));
                        // A new tracker counts samples from zero: its first sample is the next one fed.
                        if (origin_) origin_ = next_;
                    }
                    kind_ = sh_.instrument;
                    chord_tracker_ = kind_ != "chords" ? nullptr
                                   : std::make_unique<dsp::ChordTracker>(dsp::ChordConfig{.sample_rate = std::uint32_t(eng_.sample_rate())});
                    live_chord_.reset();
                    if (kind_ == "harmonica") harp_ = dsp::RichterHarmonica(sh_.key);
                    prev_hole_.reset();
                    sh_.inst_changed = false;
                }
                if (sh_.guide_changed) guide_ = std::move(sh_.guide), sh_.guide = {}, sh_.guide_changed = false;
                rtt_ = sh_.cal.state == "done" ? std::uint64_t(sh_.cal.round_trip_samples) : 0;
            }
            if (!origin_) origin_ = next_ = b.first_sample;
            // Keep tracker time == master time: a dropped block (xrun, full queue) becomes
            // silence; a gap over a second just re-anchors instead of feeding that much silence.
            if (b.first_sample > next_ + eng_.sample_rate()) {
                *origin_ += b.first_sample - next_;
                next_ = b.first_sample;
            }
            for (; next_ < b.first_sample; ++next_) feed(0.0f, hop);
            for (std::uint32_t i = 0; i < b.n; ++i, ++next_) feed(b.s[i], hop);
            calibrate(b);
        }
    }

private:
    void feed(float x, std::vector<float>& hop) {
        if (chord_tracker_) {
            ChordOut c;
            if (chord_tracker_->process(x, c.frame)) {
                live_chord_.push(c.frame);
                c.frame.sample_index = next_ + 1 - std::min<std::uint64_t>(next_ + 1, dsp::ChordTracker::kFrame / 2);
                c.chord = live_chord_.chord(), c.alternative = live_chord_.alternative();
                c.confidence = live_chord_.confidence(), c.alternative_confidence = live_chord_.probability(c.alternative);
                chords_.push(c);  // full: dropped, as with pitch frames
            }
        }
        hop.push_back(x);
        if (hop.size() < 256) return;
        dsp::PitchFrame fr;
        if (tracker_->process(hop.data(), fr)) publish(fr);
        hop.clear();
    }

    void publish(const dsp::PitchFrame& fr) {
        const auto st = classifier_.push(fr.pitched ? std::optional<double>(fr.midi_float) : std::nullopt);
        PitchOut o{};
        o.sample = *origin_ + fr.sample_index;
        o.rms_db = fr.rms_db, o.freq_hz = fr.freq_hz, o.midi_float = fr.midi_float, o.confidence = fr.confidence;
        o.bands_db = fr.bands_db;
        o.pitched = fr.pitched && kind_ != "chords";  // one pitch read out of a chord means nothing
        std::string state = dsp::to_string(st);
        if (o.pitched && kind_ != "harmonica") {
            o.cents = 100.0f * (fr.midi_float - std::round(fr.midi_float));
        } else if (o.pitched) {
            const auto want = expected(o.sample);
            const auto res = harp_.resolve(fr.midi_float, {.expected = want, .prev_hole = prev_hole_,
                                                           .bending_down = st == dsp::PitchState::Bend && classifier_.direction() < 0});
            if (res) {
                prev_hole_ = res->pos.hole;
                o.guided = want && want->hole == res->pos.hole && want->breath == res->pos.breath;
                o.resolved = true, o.ambiguous = res->ambiguous;
                o.hole = std::int8_t(res->pos.hole), o.bend = std::int8_t(res->pos.bend), o.breath = res->pos.breath;
                o.cents = float(res->cents_offset);
                if (res->pos.bend < 0 && st == dsp::PitchState::Stable) state = "bend_hold";
            } else {
                o.cents = 100.0f * (fr.midi_float - std::round(fr.midi_float));
            }
        }
        std::strncpy(o.state, state.c_str(), sizeof o.state - 1);
        out_.push(o);  // a full queue drops the frame: the IPC thread only shows the latest anyway
    }

    // The tab position the song expects at the frame's song time, as the player heard it
    // (one round trip earlier, as in the IPC thread's aligned_song_time_sec).
    std::optional<dsp::ReedPosition> expected(std::uint64_t sample) const {
        const auto& g = guide_;
        if (g.notes.empty() || sample < g.start_sample + rtt_) return std::nullopt;
        const auto rel = sample - rtt_ - g.start_sample;
        const double t = double(g.loop_start + (g.loop ? rel % g.len : std::min(rel, g.len))) / eng_.sample_rate() * g.rate;
        auto it = std::upper_bound(g.notes.begin(), g.notes.end(), t, [](double v, const Shared::Expect& e) { return v < e.start; });
        if (it == g.notes.begin() || t >= std::prev(it)->end) return std::nullopt;
        return std::prev(it)->pos;
    }

    // Loopback calibration (spec §3.1): emit a burst at T0, find it in the mic stream at T1.
    void calibrate(const audio::InputBlock& b) {
        if (calibrate_cancel.exchange(false)) attempt_ = 0;
        if (calibrate_request.exchange(false)) {
            lags_.clear();
            attempt_ = 0;
            set_cal([](Calibration& c) { c = {.state = "running"}; });
            schedule_next();
        }
        if (attempt_ == 0 || attempt_ > kBursts) return;
        // Collect the window [burst_at_, burst_at_ + W) from this block.
        const auto end = burst_at_ + window_;
        for (std::uint32_t i = 0; i < b.n; ++i) {
            const auto t = b.first_sample + i;
            if (t >= burst_at_ && t < end) cap_[t - burst_at_] = b.s[i];
        }
        if (b.first_sample + b.n < end) return;

        const auto& burst = eng_.burst();
        const auto d = audio::detect_burst(cap_.data(), cap_.size(), burst.data(), burst.size(), 1000.0, eng_.sample_rate());
        if (d) lags_.push_back(std::int64_t(d->lag));
        set_cal([&](Calibration& c) { c.attempts = attempt_, c.detected = int(lags_.size()); });
        if (attempt_ < kBursts) {
            schedule_next();
            return;
        }
        attempt_ = 0;
        if (lags_.size() < 3) {
            set_cal([&](Calibration& c) {
                c.state = "failed";
                c.error = "burst heard in " + std::to_string(lags_.size()) + " of " + std::to_string(kBursts) +
                          " attempts: check the speaker/mic loopback and levels";
            });
            return;
        }
        std::sort(lags_.begin(), lags_.end());
        const auto median = lags_[lags_.size() / 2];
        const double spread = double(lags_.back() - lags_.front()) * 1000.0 / eng_.sample_rate();
        set_cal([&](Calibration& c) {
            c.state = "done";
            c.source = "measured";
            c.round_trip_samples = median;
            c.spread_ms = spread;
        });
    }

    void schedule_next() {
        window_ = std::uint64_t(kCalWindowSec * eng_.sample_rate()) + eng_.burst().size();
        cap_.assign(window_, 0.0f);
        // Far enough ahead that the callback hasn't rendered that period yet.
        burst_at_ = eng_.clock() + eng_.sample_rate() / 10;
        eng_.schedule_burst(burst_at_);
        ++attempt_;
    }

    template <class F>
    void set_cal(F f) {
        std::lock_guard lk(sh_.mu);
        f(sh_.cal);
    }

    audio::JackEngine& eng_;
    Shared& sh_;
    rt::SpscQueue<PitchOut, 1024>& out_;
    rt::SpscQueue<ChordOut, 64>& chords_;
    std::unique_ptr<dsp::ChordTracker> chord_tracker_;  // only while the instrument is "chords"
    dsp::LiveChord live_chord_;
    std::unique_ptr<dsp::PitchTracker> tracker_;
    std::string kind_ = "harmonica";
    dsp::BendClassifier classifier_;
    dsp::RichterHarmonica harp_{"C"};
    std::optional<int> prev_hole_;
    Shared::Guide guide_;
    std::uint64_t rtt_ = 0;
    std::optional<std::uint64_t> origin_;
    std::uint64_t next_ = 0;
    // calibration
    int attempt_ = 0;
    std::uint64_t burst_at_ = 0, window_ = 0;
    std::vector<float> cap_;
    std::vector<std::int64_t> lags_;
};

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

// A random (version 4) UUID: the API stores the take as the session of this id, once.
std::string new_id() {
    std::random_device rd;
    std::string s = "xxxxxxxx-xxxx-4xxx-8xxx-xxxxxxxxxxxx";
    for (char& c : s)
        if (c == 'x') c = "0123456789abcdef"[rd() & 15];
    return s;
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
    std::signal(SIGINT, [](int) { g_stop = 1, g_quit = 1; });
    std::signal(SIGTERM, [](int) { g_stop = 1, g_quit = 1; });
    std::signal(SIGHUP, [](int) { g_stop = 1, g_quit = 1; });  // the terminal was closed
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, nullptr);  // blocked over a restart of our own

    net::WsServer ws(args.port);  // first: a second engine stops here, before it touches the audio
    session::TakeBox box(args.takes);
    auto eng = open_engine(args.eng);
    if (!eng) return 0;
    const double sr = eng->sample_rate();
    Shared shared;
    if (!known_instrument(args.instrument)) throw std::runtime_error("unknown instrument " + args.instrument);
    shared.instrument = args.instrument;
    shared.key = args.key;
    shared.inst_changed = true;
    auto pitch_q = std::make_unique<rt::SpscQueue<PitchOut, 1024>>();
    auto chord_q = std::make_unique<rt::SpscQueue<ChordOut, 64>>();
    Worker worker(*eng, shared, *pitch_q, *chord_q);
    std::thread dsp([&] {
        sched_param p{.sched_priority = 10};  // below PipeWire's callback; best effort
        pthread_setschedparam(pthread_self(), SCHED_FIFO, &p);
        worker.run();
    });
    struct Join {  // an exception below must still stop the worker, or the program aborts
        std::thread& t;
        ~Join() {
            g_stop = 1;
            if (t.joinable()) t.join();
        }
    } join{dsp};
    std::cerr << "f0craft-rt: " << sr << " Hz, period " << eng->buffer_size() << ", ws://127.0.0.1:" << args.port
              << "/stream\n";

    std::array<std::uint8_t, 128> vel{};
    std::array<std::uint64_t, 128> on_sample{};
    // Live controls, omni (all channels share them, like vel): wheel, sustain, mod, RPN 0 range.
    std::array<bool, 128> sustained{};  // key released while the pedal holds it
    bool pedal = false;
    int wheel = 0, mod = 0, rpn_msb = 127, rpn_lsb = 127;
    double bend_range = 2.0;
    std::optional<PitchOut> pitch;
    std::optional<ChordOut> chord;
    bool was_pitched = false;

    // What was played during the current jam (spec §3.1 thread 3). Reserved up front; the IPC
    // thread isn't real-time, the reserve just avoids regrowth mid-session.
    struct Recording {
        bool active = false;
        std::uint64_t start_sample = 0;
        double loop_start = 0, loop_end = 0;
        bool loop = false;
        std::uint64_t length = 0;  // samples per pass
        double bpm = 0;            // song tempo of the click; the engine clicks at bpm * rate
        double rate = 1;           // song seconds per played second
        std::string audio_path;    // "" for a click-only jam (drills)
        json tag;                  // the client's label for this jam, echoed in session_take
        Calibration cal;           // at the start: used if the devices have changed since
        std::vector<audio::MidiEvent> midi;
        std::vector<PitchOut> frames;
        std::vector<dsp::ChordFrame> chords;
    } rec;
    rec.midi.reserve(100'000);
    rec.frames.reserve(200'000);  // ~18 min of pitch frames

    auto calibration = [&] {
        std::lock_guard lk(shared.mu);
        return shared.cal;
    };
    // A round trip belongs to the devices it was measured on. When they change, so does the
    // calibration: the one measured on them before, or none (the UI then looks for a stored one).
    struct Setup {
        std::string mic, output;
        bool operator==(const Setup&) const = default;
        std::string uid(double sr, std::uint32_t period) const {
            return mic + (output.empty() ? "" : " > " + output) + "@" + std::to_string(int(sr)) + "/" + std::to_string(period);
        }
    } setup;
    std::map<std::string, Calibration> measured;
    auto check_setup = [&](const audio::JackEngine::Links& l) {
        const Setup now{l.mic_port, l.output_port.substr(0, l.output_port.find(':'))};
        // Unplugged: nothing to calibrate, and the same devices may be back in a moment.
        if (now == setup || now.mic.empty() || (now.output.empty() && !setup.output.empty())) return;
        const auto id = [&](const Setup& s) { return s.uid(sr, eng->buffer_size()); };
        std::lock_guard lk(shared.mu);
        if (shared.cal.state == "running") worker.calibrate_cancel = true;
        if (!setup.mic.empty()) {
            if (shared.cal.state == "done") measured[id(setup)] = shared.cal;
            const auto it = measured.find(id(now));
            shared.cal = it != measured.end() ? it->second : Calibration{};
        }
        setup = now;
    };
    // MIDI only waits for the output half of the round trip (see finish_recording).
    auto midi_compensation = [&](const Calibration& cal) {
        const std::int64_t rtt = cal.state == "done" ? cal.round_trip_samples : 0;
        return std::max<std::int64_t>(0, rtt - std::int64_t(eng->reported_capture_latency()));
    };
    // Sends the takes of the jam that just ended, on the song timeline (see session_take.hpp).
    auto finish_recording = [&](const char* reason) {
        if (!rec.active) return;
        rec.active = false;
        auto cal = calibration();
        if (cal.state != "done") cal = rec.cal;
        const std::int64_t rtt = cal.state == "done" ? cal.round_trip_samples : 0;
        // The mic hears the player one full round trip after the music left the engine. MIDI
        // only waits for the output half: estimated as the round trip minus the input latency
        // the driver reports (the input side is the one drivers report well).
        // ponytail: estimate; a MIDI-in -> audio-out loopback would measure it.
        const std::int64_t midi_comp = midi_compensation(cal);
        // Takes are timed in played samples, then moved onto the song's timeline.
        const auto loop_start_samples = std::int64_t(rec.loop_start / rec.rate * sr);
        auto timeline = [&](std::int64_t comp) {
            return session::Timeline{.sample_rate = std::uint32_t(sr), .origin = std::int64_t(rec.start_sample) + comp,
                                     .loop_start = double(loop_start_samples) / sr};
        };
        std::string kind, key;
        {
            std::lock_guard lk(shared.mu);
            kind = shared.instrument, key = shared.key;
        }
        json takes = json::object();
        if (!rec.midi.empty()) {
            auto m = session::midi_take(rec.midi, eng->clock(), timeline(midi_comp));
            session::to_song_time(m, rec.rate);
            takes["midi"] = std::move(m);
        }
        auto heard = kind == "chords" ? session::chord_take(rec.chords, timeline(rtt))
                   : kind == "harmonica" ? session::harmonica_take(rec.frames, timeline(rtt), key)
                   : kind == "voice" ? session::sung_take(rec.frames, timeline(rtt), instrument_name(kind, key))
                                         : session::pitched_take(rec.frames, timeline(rtt), instrument_name(kind, key));
        session::to_song_time(heard, rec.rate);
        if (!heard.notes.empty() || !heard.chords.empty()) takes["audio"] = std::move(heard);
        // Song seconds since the region started, and per pass.
        const double played = (double(eng->clock()) - double(rec.start_sample)) / sr * rec.rate;
        const double len = double(rec.length) / sr * rec.rate;
        const auto id = new_id();
        const std::string msg = json{{"type", "session_take"},
                          {"take_id", id},
                          {"reason", reason},  // stopped | finished
                          {"tag", rec.tag},
                          {"instrument", {{"kind", kind}, {"key", key}}},
                          {"passes", played <= 0 ? 0 : rec.loop ? int(std::ceil(played / len)) : 1},
                          {"jam", {{"audio_path", rec.audio_path}, {"loop_start_sec", rec.loop_start},
                                   {"loop_end_sec", rec.loop_end}, {"loop", rec.loop}, {"playback_rate", rec.rate},
                                   // continuous song time (across loop passes) when playback stopped
                                   {"end_sec", rec.loop_start + (rec.loop ? played : std::min(played, len))}}},
                          {"compensation_ms", {{"mic", double(rtt) * 1000 / sr}, {"midi", double(midi_comp) * 1000 / sr}}},
                          {"calibrated", cal.state == "done"},
                          {"takes", takes}}
                         .dump();
        // A jam nobody labelled has nowhere to be stored.
        if (!rec.tag.is_null() && played > 0 && !takes.empty()) box.add(id, msg);
        ws.broadcast(msg);
        rec.midi.clear();
        rec.frames.clear();
        rec.chords.clear();
    };
    auto next_tick = Clock::now();
    const auto tick = std::chrono::microseconds(16'667);
    auto next_link_check = Clock::now();
    auto links = eng->links();
    check_setup(links);
    json devices = {{"inputs", json::array()}, {"outputs", json::array()}};  // refreshed with the links

    auto on_message = [&](std::string_view text) {
        json msg = json::parse(text, nullptr, false);
        const auto text_of = [&](const char* k) { return msg.is_object() && msg.contains(k) && msg[k].is_string() ? msg[k].get<std::string>() : ""; };
        if (text_of("type") != "command") return;
        const std::string action = text_of("action");
        const json params = msg.contains("params") && msg["params"].is_object() ? msg["params"] : json::object();
        auto reply = [&](bool ok, const std::string& detail) {
            ws.broadcast(json{{"type", "command_result"}, {"action", action}, {"ok", ok}, {"detail", detail}}.dump());
        };
        try {
            if (action == "start_calibration") {
                if (eng->playing()) return reply(false, "stop the jam before calibrating");
                worker.calibrate_request = true;
                reply(true, "");
            } else if (action == "set_instrument") {
                const auto kind = params.value("kind", std::string("harmonica"));
                const auto key = params.value("key", std::string("C"));
                if (!known_instrument(kind)) return reply(false, "unknown instrument " + kind);
                if (kind == "harmonica") dsp::RichterHarmonica check(key);  // throws on an unknown key
                if (rec.active) return reply(false, "stop the jam before changing instrument");
                std::lock_guard lk(shared.mu);
                shared.instrument = kind, shared.key = key;
                shared.inst_changed = true;
                reply(true, "");
            } else if (action == "start_jam") {
                // At a rate other than 1, audio_path is the song already stretched to it (f0craft-api
                // POST /stretch); region, bpm and duration stay in song units and are converted here.
                const double rate = params.value("playback_rate", 1.0);
                if (!(rate >= 0.5 && rate <= 1.25)) return reply(false, "playback_rate must be 0.5 to 1.25");
                audio::JamParams jp;
                jp.rate = rate;
                const auto path = params.value("audio_path", std::string());
                if (!path.empty()) {
                    jp.stereo = load_stereo(path, std::uint32_t(sr));
                } else {  // click track only, e.g. a drill: silence of the given length
                    const double d = params.value("duration_sec", 0.0);
                    if (d <= 0 || d > 600) return reply(false, "give audio_path, or duration_sec up to 600");
                    jp.stereo.assign(std::size_t(d / rate * sr) * 2, 0.0f);
                }
                // The part by a synth beside the recording, for the crossfader (set_mix); already
                // stretched to the same rate.
                if (const auto part = params.value("part_path", std::string()); !part.empty())
                    jp.part = load_stereo(part, std::uint32_t(sr));
                const auto frames = jp.stereo.size() / 2;
                jp.loop_start = std::uint64_t(std::max(0.0, params.value("loop_start_sec", 0.0)) / rate * sr);
                const double le = params.value("loop_end_sec", 0.0);
                jp.loop_end = le > 0 ? std::min<std::uint64_t>(std::uint64_t(le / rate * sr), frames) : frames;
                if (jp.loop_end <= jp.loop_start) return reply(false, "empty loop");
                // count_in: one bar of clicks before the song, with or without the click after it.
                const bool click = params.value("metronome_enabled", false), lead = params.value("count_in", click);
                if (click || lead) jp.bpm = params.value("bpm", 0.0) * rate;
                jp.click = click;
                jp.loop = params.value("loop", false);
                jp.beat_offset_sec = params.value("beat_offset_sec", 0.0) / rate;
                const double count_in = lead && jp.bpm > 0 ? 4 * 60.0 / jp.bpm : 0.0;  // one bar of clicks
                jp.start_sample = eng->clock() + std::uint64_t((0.1 + count_in) * sr);
                {
                    // expected: [{start_sec, end_sec, hole, breath: "blow"|"draw", bend}] in song seconds.
                    Shared::Guide g{.start_sample = jp.start_sample, .loop_start = jp.loop_start,
                                    .len = jp.loop_end - jp.loop_start, .loop = jp.loop, .rate = rate};
                    for (const auto& e : params.value("expected", json::array())) {
                        const int hole = e.at("hole").get<int>();
                        if (hole < 1 || hole > 10) return reply(false, "expected hole must be 1 to 10");
                        const auto breath = e.at("breath").get<std::string>() == "draw" ? dsp::Breath::Draw : dsp::Breath::Blow;
                        g.notes.push_back({e.at("start_sec").get<double>(), e.at("end_sec").get<double>(),
                                           {.hole = hole, .breath = breath, .bend = e.value("bend", 0), .midi = 0}});
                    }
                    std::sort(g.notes.begin(), g.notes.end(), [](const auto& a, const auto& b) { return a.start < b.start; });
                    std::lock_guard lk(shared.mu);
                    shared.guide = std::move(g), shared.guide_changed = true;
                }
                eng->stop_jam();
                finish_recording("stopped");  // a jam restarted without stopping still hands in its take
                rec.active = true;
                rec.cal = calibration();
                rec.start_sample = jp.start_sample;
                rec.loop_start = double(jp.loop_start) / sr * rate;
                rec.loop_end = double(jp.loop_end) / sr * rate;
                rec.rate = rate;
                rec.loop = jp.loop;
                rec.length = jp.loop_end - jp.loop_start;
                rec.bpm = jp.bpm / rate;
                rec.audio_path = path;
                rec.tag = params.value("tag", json(nullptr));
                eng->start_jam(std::move(jp));
                reply(true, "");
            } else if (action == "set_audio_devices") {
                // The mic's capture port and the playback device; "" = the first physical one.
                const auto in = params.value("input", std::string()), out = params.value("output", std::string());
                auto has = [&](bool capture, auto match) {
                    for (const auto& d : eng->devices(capture)) if (match(d)) return true;
                    return false;
                };
                if (!in.empty() && !has(true, [&](const auto& d) { return std::find(d.ports.begin(), d.ports.end(), in) != d.ports.end(); }))
                    return reply(false, "no input called " + in);
                if (!out.empty() && !has(false, [&](const auto& d) { return d.name == out; }))
                    return reply(false, "no output called " + out);
                if (calibration().state == "running") return reply(false, "wait for the calibration to finish");
                eng->use_audio(in, out);
                links = eng->links();
                check_setup(links);
                reply(true, "");
            } else if (action == "set_mix") {
                const float a = params.value("recording", 1.0f), b = params.value("part", 1.0f);
                if (!(a >= 0 && a <= 1 && b >= 0 && b <= 1)) return reply(false, "recording and part are 0 to 1");
                eng->set_mix(a, b);
                reply(true, "");
            } else if (action == "stop_jam") {
                eng->stop_jam();
                {
                    std::lock_guard lk(shared.mu);
                    shared.guide = {}, shared.guide_changed = true;
                }
                finish_recording("stopped");
                reply(true, "");
            } else if (action == "set_calibration") {
                // A round trip stored earlier for this device (f0craft-api), applied without beeping.
                const auto samples = params.at("round_trip_samples").get<std::int64_t>();
                if (samples <= 0) return reply(false, "round_trip_samples must be positive");
                std::lock_guard lk(shared.mu);
                shared.cal = {.state = "done", .source = "stored", .round_trip_samples = samples};
                reply(true, "");
            } else if (action == "send_takes") {
                // A client that has just connected asks for what was played while nobody saved it.
                for (const auto& [id, take] : box.waiting()) ws.broadcast(take);
            } else if (action == "take_saved") {
                box.done(params.value("take_id", std::string()), params.value("refused", false));
            } else if (action == "paint_ack") {
                // Latency probe: the UI reports when it drew an event; relay to all clients.
                ws.broadcast(json{{"type", "paint_ack"}, {"params", params}}.dump());
            } else {
                reply(false, "unknown action");
            }
        } catch (const std::exception& e) {
            reply(false, e.what());
        }
    };

    while (!g_stop && eng->alive()) {
        ws.poll(1, on_message);
        bool urgent = false;
        audio::MidiEvent m;
        while (eng->midi.pop(m)) {
            if (rec.active) rec.midi.push_back(m);
            const auto type = m.status & 0xF0;
            if (type == 0x90 && m.d2 > 0) {
                vel[m.d1 & 127] = m.d2, on_sample[m.d1 & 127] = m.sample, sustained[m.d1 & 127] = false;
                urgent = true;
            } else if (type == 0x80 || (type == 0x90 && m.d2 == 0)) {
                if (pedal && vel[m.d1 & 127]) sustained[m.d1 & 127] = true;
                else vel[m.d1 & 127] = 0;
                urgent = true;
            } else if (type == 0xE0) {
                wheel = ((m.d2 << 7) | m.d1) - 8192;
                urgent = true;
            } else if (type == 0xB0) {
                const int v = m.d2 & 127;
                switch (m.d1 & 127) {
                    case 64:
                        pedal = v >= 64;
                        if (!pedal)
                            for (int k = 0; k < 128; ++k)
                                if (sustained[k]) sustained[k] = false, vel[k] = 0;
                        urgent = true;
                        break;
                    case 1: mod = v; break;
                    case 101: rpn_msb = v; break;
                    case 100: rpn_lsb = v; break;
                    case 6: if (rpn_msb == 0 && rpn_lsb == 0) bend_range = v; break;
                    case 38: if (rpn_msb == 0 && rpn_lsb == 0) bend_range = std::floor(bend_range) + v / 100.0; break;
                    case 98: case 99: rpn_msb = rpn_lsb = 127; break;
                    case 121:  // reset all controllers
                        wheel = mod = 0, pedal = false;
                        for (int k = 0; k < 128; ++k)
                            if (sustained[k]) sustained[k] = false, vel[k] = 0;
                        break;
                }
            }
        }
        for (ChordOut c; chord_q->pop(c);) {
            if (rec.active) rec.chords.push_back(c.frame);
            urgent |= !chord || chord->chord != c.chord;
            chord = c;
        }
        PitchOut p;
        while (pitch_q->pop(p)) {
            if (rec.active) rec.frames.push_back(p);
            if (p.pitched != was_pitched) urgent = true;  // onsets/releases go out now, not on the tick
            was_pitched = p.pitched;
            pitch = p;
        }
        // A jam that plays once stops itself: after the region, one round trip (the mic hears
        // the last note that late) and a moment for that note's release.
        if (rec.active && !rec.loop) {
            const auto c = calibration();
            const auto tail = std::uint64_t((c.state == "done" ? c.round_trip_samples : 0) + std::int64_t(0.4 * sr));
            if (eng->clock() >= rec.start_sample + rec.length + tail) {
                eng->stop_jam();
                finish_recording("finished");
                urgent = true;
            }
        }
        const auto now = Clock::now();
        if (now >= next_link_check) {  // a USB interface that dropped off and came back gets rewired
            if (eng->reconnect()) {  // a keyboard was unplugged: let go of the notes it held
                for (int n = 0; n < 128; ++n)
                    if (vel[n]) {
                        if (rec.active) rec.midi.push_back({eng->clock(), 0x80, std::uint8_t(n), 0});
                        vel[n] = 0, sustained[n] = false;
                    }
                if (rec.active && pedal) rec.midi.push_back({eng->clock(), 0xB0, 64, 0});
                pedal = false, wheel = mod = 0;
            }
            links = eng->links();
            check_setup(links);
            devices = {{"inputs", json::array()}, {"outputs", json::array()}};
            for (const auto& d : eng->devices(true)) devices["inputs"].push_back({{"name", d.name}, {"ports", d.ports}});
            for (const auto& d : eng->devices(false)) devices["outputs"].push_back({{"name", d.name}, {"ports", d.ports}});
            next_link_check = now + std::chrono::seconds(1);
        }
        if (!urgent && now < next_tick) continue;
        next_tick = std::max(next_tick + tick, now - tick);
        if (!ws.clients()) continue;

        const auto clk = eng->clock();
        const Calibration cal = calibration();
        std::string kind, key;
        {
            std::lock_guard lk(shared.mu);
            kind = shared.instrument, key = shared.key;
        }
        const double st = eng->song_time(clk);
        json jam = nullptr;
        if (rec.active) {
            const double rel = (double(clk) - double(rec.start_sample)) / sr * rec.rate;  // song s; < 0 counting in
            const double len = double(rec.length) / sr * rec.rate;
            jam = {{"loop", rec.loop}, {"region_start_sec", rec.loop_start}, {"region_end_sec", rec.loop_end},
                   {"elapsed_sec", rel}, {"pass", rel < 0 ? 0 : rec.loop ? int(rel / len) + 1 : 1},
                   {"finished", !rec.loop && rel >= len}, {"bpm", rec.bpm}, {"playback_rate", rec.rate}, {"audio_path", rec.audio_path},
                   {"tag", rec.tag}};
        }
        json notes = json::array();
        const auto mc = std::uint64_t(midi_compensation(cal));
        for (int n = 0; n < 128; ++n)
            if (vel[n]) {
                // Where in the song the key was pressed, as the player heard it (null outside a jam).
                const double at = on_sample[n] >= mc ? eng->song_time(on_sample[n] - mc) : -1;
                notes.push_back({{"note", n}, {"velocity", vel[n]}, {"on_sample", on_sample[n]},
                                 {"held_ms", double(clk - std::min(clk, on_sample[n])) * 1000.0 / sr},
                                 {"song_time_sec", at >= 0 ? json(at) : json(nullptr)}, {"sustained", sustained[n]}});
            }
        json in = nullptr;
        if (pitch) {
            const auto& q = *pitch;
            // Mic samples arrive one round trip after the sound that caused them was played
            // (spec §3.1 step 4): compare against the timeline at sample - round_trip.
            const auto rtt = cal.state == "done" ? std::uint64_t(cal.round_trip_samples) : 0;
            const double aligned = q.sample >= rtt ? eng->song_time(q.sample - rtt) : -1;
            const float peak = eng->take_input_peak();
            in = {{"sample_index", q.sample}, {"rms_db", q.rms_db}, {"peak_db", 20.0f * std::log10(std::max(peak, 1e-6f))}, {"pitched", q.pitched},
                  {"freq_hz", q.pitched ? json(q.freq_hz) : json(nullptr)},
                  {"midi_float", q.pitched ? json(q.midi_float) : json(nullptr)},
                  {"cents_offset", q.pitched ? json(q.cents) : json(nullptr)}, {"confidence", q.confidence},
                  {"aligned_song_time_sec", aligned >= 0 ? json(aligned) : json(nullptr)},
                  {"harmonica", q.resolved ? json{{"key", key}, {"hole", q.hole}, {"breath", dsp::to_string(q.breath)},
                                                  {"bend_semitones", q.bend}, {"state", q.state}, {"ambiguous", q.ambiguous},
                                                  {"guided", q.guided}}
                                           : json(nullptr)}};
        }
        json chord_now = nullptr;  // null: another instrument, or no chord sounding
        if (kind == "chords" && chord && chord->chord != dsp::kNoChord) {
            const auto& c = *chord;
            chord_now = {{"symbol", dsp::chord_symbol(c.chord)}, {"root", dsp::chord_root(c.chord)},
                         {"quality", dsp::kChordQualities[std::size_t(c.chord / 12)].quality}, {"confidence", c.confidence},
                         {"alternative", {{"symbol", dsp::chord_symbol(c.alternative)}, {"confidence", c.alternative_confidence}}},
                         {"sample_index", c.frame.sample_index}};
        }
        json frame = {
            {"type", "telemetry"},
            {"sample_clock", clk},
            {"sample_rate", sr},
            {"epoch_us", eng->sample_to_epoch_us(clk)},
            {"song_time_sec", st >= 0 ? json(st) : json(nullptr)},
            {"transport_state", !eng->playing() ? "stopped" : st < 0 ? "count_in" : "playing"},
            {"jam", jam},
            {"instrument", {{"kind", kind}, {"key", key}}},
            {"audio_links", {{"mic", links.mic}, {"outputs", links.outputs}, {"mic_port", links.mic_port},
                             {"output_port", links.output_port}, {"input_choice", eng->options().input_port},
                             {"output_choice", eng->options().output_device}}},
            {"audio_devices", devices},
            {"audio_input", in},
            {"chord", chord_now},
            {"active_midi_notes", notes},
            {"midi_controls", {{"pitch_bend_cents", wheel * bend_range * 100.0 / 8192.0}, {"bend_range_semitones", bend_range},
                               {"sustain", pedal}, {"modulation", mod}}},
            {"calibration", {{"state", cal.state}, {"source", cal.source}, {"round_trip_samples", cal.round_trip_samples},
                             {"device_uid", setup.uid(sr, eng->buffer_size())},
                             {"device_name", links.mic ? setup.mic : ""},
                             {"round_trip_ms", double(cal.round_trip_samples) * 1000.0 / sr}, {"spread_ms", cal.spread_ms},
                             {"bursts_detected", cal.detected}, {"bursts_attempted", cal.attempts}, {"error", cal.error},
                             {"reported_ms", double(eng->reported_capture_latency() + eng->reported_playback_latency()) * 1000.0 / sr}}},
            {"stats", {{"buffer_size", eng->buffer_size()}, {"input_drops", eng->input_drops()}, {"midi_drops", eng->midi_drops()},
                       {"lost_samples", eng->lost_samples()},
                       {"limited_periods", eng->limited_periods()}, {"output_muted", eng->output_muted()}}},
        };
        ws.broadcast(frame.dump());
    }
    const bool lost = !eng->alive();
    finish_recording("stopped");  // stopped in the middle of a jam: its take waits in the box
    ws.poll(50, [](std::string_view) {});
    g_stop = 1;
    dsp.join();
    if (lost && !g_quit) {
        std::cerr << "f0craft-rt: the audio system went away. Starting again when it is back.\n";
        setenv(kRestarted, "1", 1);
        // A stop arriving from here on waits for the new process, which obeys it.
        sigset_t term;
        sigemptyset(&term);
        for (int sig : {SIGINT, SIGTERM, SIGHUP}) sigaddset(&term, sig);
        sigprocmask(SIG_BLOCK, &term, nullptr);
        if (g_quit) return 0;
        execv("/proc/self/exe", argv);  // sockets close on exec
        throw std::runtime_error(std::string("could not restart: ") + std::strerror(errno));
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << "f0craft-rt: " << e.what() << '\n';
    return 1;
}
