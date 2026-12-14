// f0craft-rt: live engine (spec §3.1). Three threads:
//   1. JACK process callback (JackEngine): sample clock, mic/MIDI in, playback/click/burst out.
//   2. DSP worker: pitch tracking + bend classification + Richter mapping on the mic stream,
//      and the loopback latency calibrator.
//   3. IPC (main thread): WebSocket server, 60 Hz telemetry, commands, jam transport.
//
//   f0craft-rt [--port 9001] [--input JACK_PORT] [--no-connect] [--key C]
#include "audio/jack_engine.hpp"
#include "audio/latency_detect.hpp"
#include "dsp/bend_classifier.hpp"
#include "dsp/pitch_tracker.hpp"
#include "dsp/richter.hpp"
#include "net/ws_server.hpp"
#include "session/session_take.hpp"

#include <aubio/aubio.h>
#include <nlohmann/json.hpp>
#include <pthread.h>
#include <sys/mman.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstring>
#include <iostream>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

using namespace f0craft;
using nlohmann::json;
using Clock = std::chrono::steady_clock;

namespace {

volatile std::sig_atomic_t g_stop = 0;

using PitchOut = session::HarpFrame;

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
    std::string key = "C";
    bool key_changed = false;
};

constexpr int kBursts = 5;
constexpr double kCalWindowSec = 0.5;  // longest round trip we look for

class Worker {
public:
    Worker(audio::JackEngine& eng, Shared& sh, rt::SpscQueue<PitchOut, 1024>& out)
        : eng_(eng), sh_(sh), out_(out), tracker_({.sample_rate = eng.sample_rate()}),
          classifier_({.hop_sec = 256.0 / eng.sample_rate()}) {}

    std::atomic<bool> calibrate_request{false};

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
                if (sh_.key_changed) {
                    harp_ = dsp::RichterHarmonica(sh_.key);
                    sh_.key_changed = false;
                }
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
        hop.push_back(x);
        if (hop.size() < 256) return;
        dsp::PitchFrame fr;
        if (tracker_.process(hop.data(), fr)) publish(fr);
        hop.clear();
    }

    void publish(const dsp::PitchFrame& fr) {
        const auto st = classifier_.push(fr.pitched ? std::optional<double>(fr.midi_float) : std::nullopt);
        PitchOut o{};
        o.sample = *origin_ + fr.sample_index;
        o.rms_db = fr.rms_db, o.freq_hz = fr.freq_hz, o.midi_float = fr.midi_float, o.confidence = fr.confidence;
        o.pitched = fr.pitched;
        std::string state = dsp::to_string(st);
        if (fr.pitched) {
            const auto res = harp_.resolve(fr.midi_float, {.prev_hole = prev_hole_,
                                                           .bending_down = st == dsp::PitchState::Bend && classifier_.direction() < 0});
            if (res) {
                prev_hole_ = res->pos.hole;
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

    // Loopback calibration (spec §3.1): emit a burst at T0, find it in the mic stream at T1.
    void calibrate(const audio::InputBlock& b) {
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
    dsp::PitchTracker tracker_;
    dsp::BendClassifier classifier_;
    dsp::RichterHarmonica harp_{"C"};
    std::optional<int> prev_hole_;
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
    std::string key = "C";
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
        else if (s == "--input") a.eng.input_port = next();
        else if (s == "--no-connect") a.eng.connect_audio = false;  // tests wire their own ports
        else if (s == "--key") a.key = next();
        else throw std::runtime_error("usage: f0craft-rt [--port 9001] [--input JACK_PORT] [--no-connect] [--key C]");
    }
    return a;
}

}  // namespace

int main(int argc, char** argv) try {
    const auto args = parse(argc, argv);
    mlockall(MCL_CURRENT | MCL_FUTURE);  // best effort: no page faults in the callback
    std::signal(SIGINT, [](int) { g_stop = 1; });
    std::signal(SIGTERM, [](int) { g_stop = 1; });

    auto eng = std::make_unique<audio::JackEngine>(args.eng);  // large inline queues: heap, not stack
    const double sr = eng->sample_rate();
    Shared shared;
    shared.key = args.key;
    shared.key_changed = true;
    auto pitch_q = std::make_unique<rt::SpscQueue<PitchOut, 1024>>();
    Worker worker(*eng, shared, *pitch_q);
    std::thread dsp([&] {
        sched_param p{.sched_priority = 10};  // below PipeWire's callback; best effort
        pthread_setschedparam(pthread_self(), SCHED_FIFO, &p);
        worker.run();
    });
    net::WsServer ws(args.port);
    std::cerr << "f0craft-rt: " << sr << " Hz, period " << eng->buffer_size() << ", ws://127.0.0.1:" << args.port
              << "/stream\n";

    std::array<std::uint8_t, 128> vel{};
    std::array<std::uint64_t, 128> on_sample{};
    std::optional<PitchOut> pitch;
    bool was_pitched = false;

    // What was played during the current jam (spec §3.1 thread 3). Reserved up front; the IPC
    // thread isn't real-time, the reserve just avoids regrowth mid-session.
    struct Recording {
        bool active = false;
        std::uint64_t start_sample = 0;
        double loop_start = 0, loop_end = 0;
        std::string audio_path;
        std::vector<audio::MidiEvent> midi;
        std::vector<PitchOut> frames;
    } rec;
    rec.midi.reserve(100'000);
    rec.frames.reserve(200'000);  // ~18 min of pitch frames

    auto calibration = [&] {
        std::lock_guard lk(shared.mu);
        return shared.cal;
    };
    // Sends the takes of the jam that just ended, on the song timeline (see session_take.hpp).
    auto finish_recording = [&] {
        if (!rec.active) return;
        rec.active = false;
        const auto cal = calibration();
        const std::int64_t rtt = cal.state == "done" ? cal.round_trip_samples : 0;
        // The mic hears the player one full round trip after the music left the engine. MIDI
        // only waits for the output half: estimated as the round trip minus the input latency
        // the driver reports (the input side is the one drivers report well).
        // ponytail: estimate; a MIDI-in -> audio-out loopback would measure it.
        const std::int64_t midi_comp = std::max<std::int64_t>(0, rtt - std::int64_t(eng->reported_capture_latency()));
        const auto loop_start_samples = std::int64_t(rec.loop_start * sr);
        auto timeline = [&](std::int64_t comp) {
            return session::Timeline{.sample_rate = std::uint32_t(sr), .origin = std::int64_t(rec.start_sample) + comp,
                                     .loop_start = double(loop_start_samples) / sr};
        };
        std::string key;
        {
            std::lock_guard lk(shared.mu);
            key = shared.key;
        }
        json takes = json::object();
        if (!rec.midi.empty())
            takes["midi"] = session::midi_take(rec.midi, eng->clock(), timeline(midi_comp));
        auto harp = session::harmonica_take(rec.frames, timeline(rtt), key);
        if (!harp.notes.empty()) takes["harmonica"] = std::move(harp);
        ws.broadcast(json{{"type", "session_take"},
                          {"jam", {{"audio_path", rec.audio_path}, {"loop_start_sec", rec.loop_start},
                                   {"loop_end_sec", rec.loop_end}, {"playback_rate", 1.0},
                                   // continuous song time (across loop passes) when playback stopped
                                   {"end_sec", rec.loop_start + (double(eng->clock()) - double(rec.start_sample)) / sr}}},
                          {"compensation_ms", {{"mic", double(rtt) * 1000 / sr}, {"midi", double(midi_comp) * 1000 / sr}}},
                          {"calibrated", cal.state == "done"},
                          {"takes", takes}}
                         .dump());
        rec.midi.clear();
        rec.frames.clear();
    };
    auto next_tick = Clock::now();
    const auto tick = std::chrono::microseconds(16'667);

    auto on_message = [&](std::string_view text) {
        json msg = json::parse(text, nullptr, false);
        if (msg.is_discarded() || msg.value("type", "") != "command") return;
        const std::string action = msg.value("action", "");
        const json params = msg.value("params", json::object());
        auto reply = [&](bool ok, const std::string& detail) {
            ws.broadcast(json{{"type", "command_result"}, {"action", action}, {"ok", ok}, {"detail", detail}}.dump());
        };
        try {
            if (action == "start_calibration") {
                if (eng->playing()) return reply(false, "stop the jam before calibrating");
                worker.calibrate_request = true;
                reply(true, "");
            } else if (action == "set_harmonica_key") {
                std::lock_guard lk(shared.mu);
                shared.key = params.at("key").get<std::string>();
                shared.key_changed = true;
                reply(true, "");
            } else if (action == "start_jam") {
                if (params.value("playback_rate", 1.0) != 1.0)
                    return reply(false, "playback_rate other than 1.0 needs time-stretching (not built yet)");
                audio::JamParams jp;
                jp.stereo = load_stereo(params.at("audio_path").get<std::string>(), std::uint32_t(sr));
                const auto frames = jp.stereo.size() / 2;
                jp.loop_start = std::uint64_t(std::max(0.0, params.value("loop_start_sec", 0.0)) * sr);
                const double le = params.value("loop_end_sec", 0.0);
                jp.loop_end = le > 0 ? std::min<std::uint64_t>(std::uint64_t(le * sr), frames) : frames;
                if (jp.loop_end <= jp.loop_start) return reply(false, "empty loop");
                if (params.value("metronome_enabled", false)) jp.bpm = params.value("bpm", 0.0);
                jp.beat_offset_sec = params.value("beat_offset_sec", 0.0);
                const double count_in = jp.bpm > 0 ? 4 * 60.0 / jp.bpm : 0.0;  // one bar of clicks
                jp.start_sample = eng->clock() + std::uint64_t((0.1 + count_in) * sr);
                finish_recording();  // a jam restarted without stopping still hands in its take
                rec.active = true;
                rec.start_sample = jp.start_sample;
                rec.loop_start = double(jp.loop_start) / sr;
                rec.loop_end = double(jp.loop_end) / sr;
                rec.audio_path = params.at("audio_path").get<std::string>();
                eng->start_jam(std::move(jp));
                {
                    std::lock_guard lk(shared.mu);
                    if (params.contains("harmonica_key")) {
                        shared.key = params["harmonica_key"].get<std::string>();
                        shared.key_changed = true;
                    }
                }
                reply(true, "");
            } else if (action == "stop_jam") {
                eng->stop_jam();
                finish_recording();
                reply(true, "");
            } else if (action == "set_calibration") {
                // A round trip stored earlier for this device (f0craft-api), applied without beeping.
                const auto samples = params.at("round_trip_samples").get<std::int64_t>();
                if (samples <= 0) return reply(false, "round_trip_samples must be positive");
                std::lock_guard lk(shared.mu);
                shared.cal = {.state = "done", .source = "stored", .round_trip_samples = samples};
                reply(true, "");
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

    while (!g_stop) {
        ws.poll(1, on_message);
        bool urgent = false;
        audio::MidiEvent m;
        while (eng->midi.pop(m)) {
            if (rec.active) rec.midi.push_back(m);
            const auto type = m.status & 0xF0;
            if (type == 0x90 && m.d2 > 0) {
                vel[m.d1 & 127] = m.d2, on_sample[m.d1 & 127] = m.sample;
                urgent = true;
            } else if (type == 0x80 || (type == 0x90 && m.d2 == 0)) {
                vel[m.d1 & 127] = 0;
                urgent = true;
            }
        }
        PitchOut p;
        while (pitch_q->pop(p)) {
            if (rec.active) rec.frames.push_back(p);
            if (p.pitched != was_pitched) urgent = true;  // onsets/releases go out now, not on the tick
            was_pitched = p.pitched;
            pitch = p;
        }
        const auto now = Clock::now();
        if (!urgent && now < next_tick) continue;
        next_tick = std::max(next_tick + tick, now - tick);
        if (!ws.clients()) continue;

        const auto clk = eng->clock();
        const Calibration cal = calibration();
        std::string key;
        {
            std::lock_guard lk(shared.mu);
            key = shared.key;
        }
        const double st = eng->song_time(clk);
        const std::string device = eng->input_device();
        json notes = json::array();
        for (int n = 0; n < 128; ++n)
            if (vel[n])
                notes.push_back({{"note", n}, {"velocity", vel[n]}, {"on_sample", on_sample[n]},
                                 {"held_ms", double(clk - std::min(clk, on_sample[n])) * 1000.0 / sr}});
        json in = nullptr;
        if (pitch) {
            const auto& q = *pitch;
            // Mic samples arrive one round trip after the sound that caused them was played
            // (spec §3.1 step 4): compare against the timeline at sample - round_trip.
            const auto rtt = cal.state == "done" ? std::uint64_t(cal.round_trip_samples) : 0;
            const double aligned = q.sample >= rtt ? eng->song_time(q.sample - rtt) : -1;
            in = {{"sample_index", q.sample}, {"rms_db", q.rms_db}, {"pitched", q.pitched},
                  {"freq_hz", q.pitched ? json(q.freq_hz) : json(nullptr)},
                  {"midi_float", q.pitched ? json(q.midi_float) : json(nullptr)},
                  {"cents_offset", q.pitched ? json(q.cents) : json(nullptr)}, {"confidence", q.confidence},
                  {"aligned_song_time_sec", aligned >= 0 ? json(aligned) : json(nullptr)},
                  {"harmonica", q.resolved ? json{{"key", key}, {"hole", q.hole}, {"breath", dsp::to_string(q.breath)},
                                                  {"bend_semitones", q.bend}, {"state", q.state}, {"ambiguous", q.ambiguous}}
                                           : json(nullptr)}};
        }
        json frame = {
            {"type", "telemetry"},
            {"sample_clock", clk},
            {"sample_rate", sr},
            {"epoch_us", eng->sample_to_epoch_us(clk)},
            {"song_time_sec", st >= 0 ? json(st) : json(nullptr)},
            {"transport_state", !eng->playing() ? "stopped" : st < 0 ? "count_in" : "playing"},
            {"audio_input", in},
            {"active_midi_notes", notes},
            {"calibration", {{"state", cal.state}, {"source", cal.source}, {"round_trip_samples", cal.round_trip_samples},
                             {"device_uid", device + "@" + std::to_string(int(sr)) + "/" + std::to_string(eng->buffer_size())},
                             {"device_name", device},
                             {"round_trip_ms", double(cal.round_trip_samples) * 1000.0 / sr}, {"spread_ms", cal.spread_ms},
                             {"bursts_detected", cal.detected}, {"bursts_attempted", cal.attempts}, {"error", cal.error},
                             {"reported_ms", double(eng->reported_capture_latency() + eng->reported_playback_latency()) * 1000.0 / sr}}},
            {"stats", {{"buffer_size", eng->buffer_size()}, {"input_drops", eng->input_drops()}, {"midi_drops", eng->midi_drops()}}},
        };
        ws.broadcast(frame.dump());
    }
    g_stop = 1;
    dsp.join();
    return 0;
} catch (const std::exception& e) {
    std::cerr << "f0craft-rt: " << e.what() << '\n';
    return 1;
}
