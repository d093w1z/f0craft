#include "session/live_session.hpp"

#include "audio/latency_detect.hpp"
#include "dsp/bend_classifier.hpp"
#include "dsp/chord_tracker.hpp"
#include "dsp/hum.hpp"
#include "dsp/pitch_tracker.hpp"
#include "dsp/richter.hpp"
#include "session/session_take.hpp"
#include "session/take_box.hpp"
#include "session/wav_writer.hpp"

#include <nlohmann/json.hpp>
#ifndef _WIN32
#include <pthread.h>
#include <sys/resource.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <thread>

namespace f0craft::session {

using nlohmann::json;
using Clock = std::chrono::steady_clock;

namespace {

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
    dsp::Layout layout = dsp::Layout::Richter;
    float a4 = 440.0f;                    // reference pitch, Hz
    bool inst_changed = false;
    // Guided resolution (spec §3.2): the tab positions the song expects, in song seconds, and the
    // jam's timeline so the worker maps a frame to song time without touching the engine's jam state.
    struct Expect { double start, end; dsp::ReedPosition pos; };
    struct Guide {
        std::vector<Expect> notes;  // sorted by start
        std::int64_t start_sample = 0;
        std::uint64_t loop_start = 0, len = 1;
        bool loop = false;
        double rate = 1.0;
    } guide;
    bool guide_changed = false;
    // The take's sound on its way to the file: what the mic heard from sample `sound_next` on.
    bool sound_on = false;
    std::uint64_t sound_next = 0;
    std::vector<std::int16_t> sound;
};

constexpr int kBursts = 5;
constexpr std::chrono::microseconds kTick{16'667};  // telemetry period
// Readings in a row that agree before a note counts as settled. The first ones of an attack can be off:
// of ten plucked notes, 5 were read wrong at first, 2 after two readings that agreed, none after three.
constexpr int kSettled = 3;

bool known_instrument(const std::string& k) {
    return k == "keyboard" || k == "piano" || k == "guitar" || k == "harmonica" || k == "voice" || k == "melodic" || k == "chords";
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
    Worker(audio::EngineCore& eng, Shared& sh, rt::SpscQueue<PitchOut, 1024>& out, rt::SpscQueue<ChordOut, 64>& chords)
        : eng_(eng), sh_(sh), out_(out), chords_(chords), tracker_(std::make_unique<dsp::PitchTracker>(dsp::pitch_config("harmonica", eng.sample_rate()))),
          classifier_({.hop_sec = 256.0 / eng.sample_rate()}), hum_(std::uint32_t(eng.sample_rate())) {}

    std::atomic<bool> stop{false};  // run() returns
    std::atomic<int> hum_hz{0};     // mains hum, if that is most of what is heard
    std::atomic<bool> calibrate_request{false}, calibrate_cancel{false};

    void run() {
        std::vector<float> hop;
        hop.reserve(256);
        while (!stop) {
            audio::InputBlock b;
            if (!eng_.input.pop(b)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            {
                std::lock_guard lk(sh_.mu);
                if (sh_.inst_changed) {  // not the RT thread: building the tracker may allocate
                    if (sh_.instrument != kind_ || sh_.a4 != a4_) {
                        auto cfg = dsp::pitch_config(sh_.instrument, eng_.sample_rate());
                        cfg.tuning_a4_hz = sh_.a4;
                        tracker_ = std::make_unique<dsp::PitchTracker>(cfg);
                        // A new tracker counts samples from zero: its first sample is the next one fed.
                        if (origin_) origin_ = next_;
                    }
                    kind_ = sh_.instrument, a4_ = sh_.a4;
                    chord_tracker_ = kind_ != "chords" ? nullptr
                                   : std::make_unique<dsp::ChordTracker>(dsp::ChordConfig{.sample_rate = std::uint32_t(eng_.sample_rate()), .tuning_a4_hz = a4_});
                    live_chord_.reset();
                    if (kind_ == "harmonica") harp_ = dsp::Harp(sh_.key, sh_.layout);
                    prev_hole_.reset();
                    sh_.inst_changed = false;
                }
                if (sh_.guide_changed) guide_ = std::move(sh_.guide), sh_.guide = {}, sh_.guide_changed = false;
                rtt_ = sh_.cal.state == "done" ? std::uint64_t(sh_.cal.round_trip_samples) : 0;
                if (sh_.sound_on && b.first_sample + b.n > sh_.sound_next) {
                    if (b.first_sample > sh_.sound_next) sh_.sound.resize(sh_.sound.size() + (b.first_sample - sh_.sound_next));  // a dropout: silence keeps the rest in place
                    for (auto i = std::uint32_t(std::max(sh_.sound_next, b.first_sample) - b.first_sample); i < b.n; ++i)
                        sh_.sound.push_back(std::int16_t(std::lround(std::clamp(b.s[i], -1.0f, 1.0f) * 32767)));
                    sh_.sound_next = b.first_sample + b.n;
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
        if (hum_.process(x)) hum_hz = hum_.hz();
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
        const auto since = std::int64_t(sample) - std::int64_t(rtt_) - g.start_sample;
        if (g.notes.empty() || since < 0) return std::nullopt;
        const auto rel = std::uint64_t(since);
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

    audio::EngineCore& eng_;
    Shared& sh_;
    rt::SpscQueue<PitchOut, 1024>& out_;
    rt::SpscQueue<ChordOut, 64>& chords_;
    std::unique_ptr<dsp::ChordTracker> chord_tracker_;  // only while the instrument is "chords"
    dsp::LiveChord live_chord_;
    std::unique_ptr<dsp::PitchTracker> tracker_;
    std::string kind_ = "harmonica";
    float a4_ = 440.0f;
    dsp::BendClassifier classifier_;
    dsp::HumDetector hum_;
    dsp::Harp harp_{"C"};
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

// A random (version 4) UUID: the API stores the take as the session of this id, once.
std::string new_id() {
    std::random_device rd;
    std::string s = "xxxxxxxx-xxxx-4xxx-8xxx-xxxxxxxxxxxx";
    for (char& c : s)
        if (c == 'x') c = "0123456789abcdef"[rd() & 15];
    return s;
}

}  // namespace

struct LiveSession::Impl {
    audio::EngineCore& eng;
    Send send;
    Load load;
    const double sr;
    Shared shared;
    const std::filesystem::path takes_dir;
    TakeBox box;
    std::unique_ptr<rt::SpscQueue<PitchOut, 1024>> pitch_q = std::make_unique<rt::SpscQueue<PitchOut, 1024>>();
    std::unique_ptr<rt::SpscQueue<ChordOut, 64>> chord_q = std::make_unique<rt::SpscQueue<ChordOut, 64>>();
    Worker worker{eng, shared, *pitch_q, *chord_q};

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
    int agreeing = 0;     // readings in a row within half a semitone of the one before, up to kSettled
    float sent_midi = 0;  // the last pitch the interface was told

    // What was played during the current jam (spec §3.1 thread 3). Reserved up front; the IPC
    // thread isn't real-time, the reserve just avoids regrowth mid-session.
    struct Recording {
        bool active = false;
        std::int64_t start_sample = 0;  // where the region began, or would have: see from
        std::uint64_t from = 0;         // it was played from start_sample + from on, after a change of speed
        double loop_start = 0, loop_end = 0;
        bool loop = false;
        std::uint64_t length = 0;  // samples per pass
        double bpm = 0;            // song tempo of the click; the engine clicks at bpm * rate
        double rate = 1;           // song seconds per played second
        std::string audio_path;    // "" for a click-only jam (drills)
        bool keep = true;          // false: what is played isn't wanted, e.g. a metronome left on for an hour
        std::string id;            // of the take
        std::unique_ptr<WavWriter> sound;  // what the mic heard, if asked for
        json tag;                  // the client's label for this jam, echoed in session_take
        Calibration cal;           // at the start: used if the devices have changed since
        std::vector<audio::MidiEvent> midi;
        std::vector<PitchOut> frames;
        std::vector<dsp::ChordFrame> chords;
    } rec;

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

    Clock::time_point next_tick = Clock::now(), next_link_check = Clock::now();
    audio::EngineCore::Links links;
    json devices = {{"inputs", json::array()}, {"outputs", json::array()}};  // refreshed with the links
    std::thread dsp;

    Impl(audio::EngineCore& e, const Options& opt, Send s, Load l)
        : eng(e), send(std::move(s)), load(std::move(l)), sr(e.sample_rate()), takes_dir(opt.takes), box(opt.takes) {
        if (!known_instrument(opt.instrument)) throw std::runtime_error("unknown instrument " + opt.instrument);
        shared.instrument = opt.instrument;
        shared.key = opt.key;
        shared.inst_changed = true;
        rec.midi.reserve(100'000);
        rec.frames.reserve(200'000);  // ~18 min of pitch frames
        links = eng.links();
        check_setup(links);
        dsp = std::thread([this] {
#ifdef __ANDROID__
            setpriority(PRIO_PROCESS, 0, -16);  // "audio": apps may not ask for SCHED_FIFO. 0: this thread
#elif defined(_WIN32)
            // Windows: the thread's normal priority
#else
            sched_param p{.sched_priority = 10};  // below the audio callback; best effort
            pthread_setschedparam(pthread_self(), SCHED_FIFO, &p);
#endif
            worker.run();
        });
    }
    ~Impl() {
        worker.stop = true;
        dsp.join();
    }

    Calibration calibration() {
        std::lock_guard lk(shared.mu);
        return shared.cal;
    }

    void check_setup(const audio::EngineCore::Links& l) {
        const Setup now{l.mic_port, l.output_port.substr(0, l.output_port.find(':'))};
        // Unplugged: nothing to calibrate, and the same devices may be back in a moment.
        if (now == setup || now.mic.empty() || (now.output.empty() && !setup.output.empty())) return;
        const auto id = [&](const Setup& s) { return s.uid(sr, eng.buffer_size()); };
        std::lock_guard lk(shared.mu);
        if (shared.cal.state == "running") worker.calibrate_cancel = true;
        if (!setup.mic.empty()) {
            if (shared.cal.state == "done") measured[id(setup)] = shared.cal;
            const auto it = measured.find(id(now));
            shared.cal = it != measured.end() ? it->second : Calibration{};
        }
        setup = now;
    }

    // MIDI only waits for the output half of the round trip (see finish_recording).
    std::int64_t midi_compensation(const Calibration& cal) const {
        const std::int64_t rtt = cal.state == "done" ? cal.round_trip_samples : 0;
        const std::int64_t in = eng.reported_capture_latency(), out = eng.reported_playback_latency();
        if (!in && out) return std::min(rtt, out);  // a phone that only times its output
        return std::max<std::int64_t>(0, rtt - in);
    }

    // What was asked to be played, in song seconds whatever the speed.
    struct Plan {
        std::string audio_path;    // "" for notes or clicks only (drills)
        std::shared_ptr<const std::vector<float>> recording;
        std::vector<audio::SynthNote> backing, part;
        double length = 0, loop_start = 0, loop_end = 0;
        bool loop = false, click = false, count_in = false, with_sound = false;
        bool keep = true;          // false: what is played isn't wanted, e.g. a metronome left on for an hour
        double bpm = 0, beat_offset = 0, rate = 1;
        int beats_per_bar = 0;
        std::vector<Shared::Expect> expected;
        json tag;                  // the client's label for this jam, echoed in session_take
    } plan;

    static bool rate_ok(double rate) { return rate >= 0.5 && rate <= 1.25; }

    // The last recording asked for stays in memory. `prepare` reads it before it is played.
    struct { std::string path; std::filesystem::file_time_type changed; std::shared_future<std::shared_ptr<const std::vector<float>>> sound; } loaded;
    auto recording(const std::string& path) {
        std::error_code none;
        const auto changed = std::filesystem::last_write_time(path, none);
        if (!loaded.sound.valid() || loaded.path != path || loaded.changed != changed) {
            loaded.sound = {};
            loaded.path = path, loaded.changed = changed;
            loaded.sound = std::async(std::launch::async, [this, path]() -> std::shared_ptr<const std::vector<float>> {
                return std::make_shared<const std::vector<float>>(load(path, std::uint32_t(sr)));
            }).share();
        }
        return loaded.sound;
    }

    audio::JamParams params_of(const Plan& p) const {
        const auto frames = [&](double song_sec) { return std::uint64_t(song_sec / p.rate * sr); };
        audio::JamParams jp;
        jp.recording = p.recording, jp.backing = p.backing, jp.part = p.part;
        for (auto* notes : {&jp.backing, &jp.part})
            for (auto& n : *notes) n.start_sec /= p.rate, n.duration_sec /= p.rate;
        jp.loop_start = frames(p.loop_start), jp.loop_end = frames(p.loop_end), jp.loop = p.loop;
        jp.rate = p.rate, jp.click = p.click, jp.bpm = p.bpm * p.rate;
        jp.beat_offset_sec = p.beat_offset / p.rate, jp.beats_per_bar = p.beats_per_bar;
        return jp;
    }

    // Plays from the beginning of the region, after the count-in.
    void begin(audio::JamParams jp) {
        eng.stop_jam();
        finish_recording("stopped");  // a jam restarted without stopping still hands in its take
        const double count_in = plan.count_in && jp.bpm > 0 ? (jp.beats_per_bar ? jp.beats_per_bar : 4) * 60.0 / jp.bpm : 0.0;  // one bar of clicks
        jp.start_sample = std::int64_t(eng.clock() + std::uint64_t((0.1 + count_in) * sr));
        jp.start_sample = eng.start_jam(jp);
        record(jp);
    }

    // From here on what is heard belongs to this jam.
    void record(const audio::JamParams& jp) {
        {
            std::lock_guard lk(shared.mu);
            shared.guide = {.notes = plan.expected, .start_sample = jp.start_sample, .loop_start = jp.loop_start,
                            .len = jp.loop_end - jp.loop_start, .loop = jp.loop, .rate = jp.rate};
            shared.guide_changed = true;
        }
        rec.active = true;
        rec.cal = calibration();
        rec.start_sample = jp.start_sample;
        rec.from = jp.from;
        rec.loop_start = double(jp.loop_start) / sr * jp.rate;
        rec.loop_end = double(jp.loop_end) / sr * jp.rate;
        rec.rate = jp.rate;
        rec.loop = jp.loop;
        rec.length = jp.loop_end - jp.loop_start;
        rec.bpm = plan.bpm;
        rec.audio_path = plan.audio_path;
        rec.tag = plan.tag;
        rec.keep = plan.keep;
        rec.id = new_id();
        if (plan.with_sound) {
            rec.sound = std::make_unique<WavWriter>(takes_dir / (rec.id + ".wav"), std::uint32_t(sr));
            if (!rec.sound->ok()) {
                rec.active = false, rec.sound.reset(), eng.stop_jam();
                throw std::runtime_error("the recording can't be written to " + takes_dir.string());
            }
            std::lock_guard lk(shared.mu);
            shared.sound_next = std::uint64_t(jp.start_sample + std::int64_t(jp.from) + (rec.cal.state == "done" ? rec.cal.round_trip_samples : 0));
            shared.sound.clear(), shared.sound_on = true;
        }
    }

    // Sends the takes of the jam that just ended, on the song timeline (see session_take.hpp).
    void finish_recording(const char* reason) {
        if (!rec.active) return;
        rec.active = false;
        json sound = nullptr;
        if (rec.sound) {
            write_sound(true);
            if (rec.sound->ok() && rec.sound->samples()) sound = rec.sound->path().string();
            rec.sound.reset();
        }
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
            return session::Timeline{.sample_rate = std::uint32_t(sr), .origin = rec.start_sample + comp,
                                     .loop_start = double(loop_start_samples) / sr};
        };
        std::string kind, key;
        dsp::Layout layout;
        {
            std::lock_guard lk(shared.mu);
            kind = shared.instrument, key = shared.key, layout = shared.layout;
        }
        if (rec.from) {  // what was played before it belongs to the take before
            const auto first = rec.start_sample + std::int64_t(rec.from);
            std::erase_if(rec.midi, [&](const auto& m) { return (m.status & 0xF0) == 0x90 && std::int64_t(m.sample) < first + midi_comp; });
            std::erase_if(rec.frames, [&](const auto& f) { return std::int64_t(f.sample) < first + rtt; });
            std::erase_if(rec.chords, [&](const auto& c) { return std::int64_t(c.sample_index) < first + rtt; });
        }
        json takes = json::object();
        if (!rec.midi.empty()) {
            auto m = session::midi_take(rec.midi, eng.clock(), timeline(midi_comp));
            session::to_song_time(m, rec.rate);
            takes["midi"] = std::move(m);
        }
        auto heard = kind == "chords" ? session::chord_take(rec.chords, timeline(rtt))
                   : kind == "harmonica" ? session::harmonica_take(rec.frames, timeline(rtt), key, 256, 10, layout)
                   : kind == "voice" ? session::sung_take(rec.frames, timeline(rtt), instrument_name(kind, key))
                                         : session::pitched_take(rec.frames, timeline(rtt), instrument_name(kind, key));
        session::to_song_time(heard, rec.rate);
        if (!heard.notes.empty() || !heard.chords.empty()) takes["audio"] = std::move(heard);
        // Song seconds since the region started, and per pass.
        const double played = (double(eng.clock()) - double(rec.start_sample)) / sr * rec.rate;
        const double len = double(rec.length) / sr * rec.rate, from = double(rec.from) / sr * rec.rate;
        const auto& id = rec.id;
        const std::string msg = json{{"type", "session_take"},
                          {"take_id", id},
                          {"reason", reason},  // stopped | finished | speed: it goes on at another
                          {"tag", rec.tag},
                          {"instrument", {{"kind", kind}, {"key", key}, {"layout", dsp::to_string(layout)}}},
                          {"passes", played <= from ? 0 : rec.loop ? int(std::ceil(played / len)) : 1},
                          {"jam", {{"audio_path", rec.audio_path}, {"loop_start_sec", rec.loop_start},
                                   {"loop_end_sec", rec.loop_end}, {"loop", rec.loop}, {"playback_rate", rec.rate},
                                   {"start_sec", rec.loop_start + from},  // it was played from here on
                                   // continuous song time (across loop passes) when playback stopped
                                   {"end_sec", rec.loop_start + (rec.loop ? played : std::min(played, len))}}},
                          {"compensation_ms", {{"mic", double(rtt) * 1000 / sr}, {"midi", double(midi_comp) * 1000 / sr}}},
                          {"calibrated", cal.state == "done"},
                          {"sound_path", sound},  // a WAV file; its start is where the region starts, as the player heard it
                          {"takes", takes}}
                         .dump();
        // A jam nobody labelled has nowhere to be stored.
        if (!rec.tag.is_null() && played > from && !(takes.empty() && sound.is_null())) box.add(id, msg);
        send(msg);
        rec.midi.clear();
        rec.frames.clear();
        rec.chords.clear();
    }

    void write_sound(bool last) {
        std::vector<std::int16_t> s;
        {
            std::lock_guard lk(shared.mu);
            s.swap(shared.sound);
            if (last) shared.sound_on = false;
        }
        if (!s.empty()) rec.sound->write(s);
        if (last) rec.sound->close();
    }

    void command(std::string_view text) {
        json msg = json::parse(text, nullptr, false);
        const auto text_of = [&](const char* k) { return msg.is_object() && msg.contains(k) && msg[k].is_string() ? msg[k].get<std::string>() : ""; };
        if (text_of("type") != "command") return;
        const std::string action = text_of("action");
        const json params = msg.contains("params") && msg["params"].is_object() ? msg["params"] : json::object();
        auto reply = [&](bool ok, const std::string& detail) {
            send(json{{"type", "command_result"}, {"action", action}, {"ok", ok}, {"detail", detail}}.dump());
        };
        try {
            if (action == "start_calibration") {
                if (eng.playing()) return reply(false, "stop the jam before calibrating");
                worker.calibrate_request = true;
                reply(true, "");
            } else if (action == "set_instrument") {
                const auto kind = params.value("kind", std::string("harmonica"));
                const auto key = params.value("key", std::string("C"));
                const auto layout = dsp::layout_of(params.value("layout", std::string("richter")));
                if (!known_instrument(kind)) return reply(false, "unknown instrument " + kind);
                if (!layout) return reply(false, "layout must be richter, overblow or chromatic");
                if (kind == "harmonica") dsp::RichterHarmonica check(key);  // throws on an unknown key
                const float a4 = params.value("a4", 440.0f);
                if (!(a4 >= 390 && a4 <= 490)) return reply(false, "a4 must be 390 to 490 Hz");
                if (rec.active) return reply(false, "stop the jam before changing instrument");
                std::lock_guard lk(shared.mu);
                shared.instrument = kind, shared.key = key, shared.layout = *layout, shared.a4 = a4;
                shared.inst_changed = true;
                reply(true, "");
            } else if (action == "start_jam") {
                Plan p;
                p.rate = params.value("playback_rate", 1.0);
                if (!rate_ok(p.rate)) return reply(false, "playback_rate must be 0.5 to 1.25");
                p.audio_path = params.value("audio_path", std::string());
                // Notes for the built-in synth, [midi, start_sec, duration_sec, velocity] in song seconds.
                // "backing" is played like the recording, "part" has its own volume (set_mix). With
                // audio_path too, the recording is the backing.
                const json synth = params.value("synth", json(nullptr));
                const auto notes = [&](const char* which) {
                    std::vector<audio::SynthNote> out;
                    for (const auto& n : synth.value(which, json::array())) {
                        const audio::SynthNote s{n.at(0).get<double>(), n.at(1).get<double>(), n.at(2).get<double>(), n.at(3).get<int>()};
                        if (!(s.midi >= 0 && s.midi <= 128 && s.start_sec >= 0 && s.duration_sec >= 0 && s.start_sec + s.duration_sec <= 3600 && s.velocity >= 0 && s.velocity <= 127))
                            throw std::runtime_error("a synth note is out of range");
                        p.length = std::max(p.length, s.start_sec + s.duration_sec + audio::kSynthTail * p.rate);
                        out.push_back(s);
                    }
                    return out;
                };
                const double d = params.value("duration_sec", 0.0);
                if (!(d >= 0 && d <= 3600)) return reply(false, "duration_sec is up to 3600");
                if (!synth.is_null()) {
                    if (p.audio_path.empty()) p.backing = notes("backing");
                    p.part = notes("part");
                }
                if (!p.audio_path.empty()) {
                    p.recording = recording(p.audio_path).get();  // throws if it can't be read
                    p.length = std::max(p.length, double(p.recording->size() / 2) / sr);
                } else p.length = std::max(p.length, d);  // click track only, e.g. a drill: silence of the given length
                if (!(p.length > 0)) return reply(false, "give audio_path, or duration_sec up to 3600");
                p.with_sound = params.value("record_sound", false);
                if (p.with_sound && takes_dir.empty()) return reply(false, "no folder for recordings");
                p.loop_start = std::max(0.0, params.value("loop_start_sec", 0.0));
                p.loop_end = params.value("loop_end_sec", 0.0);
                p.loop_end = p.loop_end > 0 ? std::min(p.loop_end, p.length) : p.length;
                p.loop = params.value("loop", false);
                // count_in: one bar of clicks before the song, with or without the click after it.
                p.click = params.value("metronome_enabled", false), p.count_in = params.value("count_in", p.click);
                if (p.click || p.count_in) p.bpm = params.value("bpm", 0.0);
                p.beat_offset = params.value("beat_offset_sec", 0.0);
                p.beats_per_bar = params.value("beats_per_bar", 0);
                if (p.beats_per_bar < 0 || p.beats_per_bar > 16) return reply(false, "beats_per_bar must be 1 to 16");
                // expected: [{start_sec, end_sec, hole, breath: "blow"|"draw", bend}] in song seconds.
                for (const auto& e : params.value("expected", json::array())) {
                    const int hole = e.at("hole").get<int>();
                    if (hole < 1 || hole > 10) return reply(false, "expected hole must be 1 to 10");
                    const auto breath = e.at("breath").get<std::string>() == "draw" ? dsp::Breath::Draw : dsp::Breath::Blow;
                    p.expected.push_back({e.at("start_sec").get<double>(), e.at("end_sec").get<double>(),
                                          {.hole = hole, .breath = breath, .bend = e.value("bend", 0), .midi = 0}});
                }
                std::sort(p.expected.begin(), p.expected.end(), [](const auto& a, const auto& b) { return a.start < b.start; });
                p.tag = params.value("tag", json(nullptr));
                p.keep = params.value("record", true);
                auto jp = params_of(p);
                if (jp.loop_end <= jp.loop_start) return reply(false, "empty loop");
                plan = std::move(p);
                begin(std::move(jp));
                reply(true, "");
            } else if (action == "prepare") {  // a song was opened: its recording is likely to be played
                recording(params.value("audio_path", std::string()));
                reply(true, "");
            } else if (action == "set_speed") {
                // While it plays, without a gap. What was played so far is a take of its own.
                const double rate = params.value("playback_rate", 1.0);
                if (!rate_ok(rate)) return reply(false, "playback_rate must be 0.5 to 1.25");
                if (!rec.active) return reply(false, "nothing is playing");
                if (rate == plan.rate) return reply(true, "");
                plan.rate = rate;
                // The new speed takes over a moment ahead, which has to be longer than making its first sounds takes.
                for (double lead = 0.07; lead < 2; lead *= 2) {
                    const auto at = std::int64_t(eng.clock() + std::uint64_t(lead * sr));
                    const auto rel = at - rec.start_sample;
                    if (!rec.loop && rel >= std::int64_t(rec.length)) return reply(false, "the song is at its end");
                    auto jp = params_of(plan);
                    if (rel <= 0) {  // still counting in: again, at the new speed
                        begin(std::move(jp));
                        return reply(true, "");
                    }
                    const double song = double(rec.loop ? std::uint64_t(rel) % rec.length : std::uint64_t(rel)) * rec.rate;
                    jp.from = std::min(std::uint64_t(song / rate), jp.loop_end - jp.loop_start - 1);
                    jp.start_sample = at - std::int64_t(jp.from);
                    if (!eng.change_jam(jp)) continue;
                    finish_recording("speed");
                    record(jp);
                    return reply(true, "");
                }
                reply(false, "the computer is too busy to change the speed");
            } else if (action == "set_audio_devices") {
                // The mic's capture port and the playback device; "" = the first physical one.
                const auto in = params.value("input", std::string()), out = params.value("output", std::string());
                auto has = [&](bool capture, auto match) {
                    for (const auto& d : eng.devices(capture)) if (match(d)) return true;
                    return false;
                };
                if (!in.empty() && !has(true, [&](const auto& d) { return std::find(d.ports.begin(), d.ports.end(), in) != d.ports.end(); }))
                    return reply(false, "no input called " + in);
                if (!out.empty() && !has(false, [&](const auto& d) { return d.name == out; }))
                    return reply(false, "no output called " + out);
                if (calibration().state == "running") return reply(false, "wait for the calibration to finish");
                eng.use_audio(in, out);
                links = eng.links();
                check_setup(links);
                reply(true, "");
            } else if (action == "set_mix") {
                const float a = params.value("recording", 1.0f), b = params.value("part", 1.0f);
                if (!(a >= 0 && a <= 1 && b >= 0 && b <= 1)) return reply(false, "recording and part are 0 to 1");
                eng.set_mix(a, b);
                reply(true, "");
            } else if (action == "stop_jam") {
                eng.stop_jam();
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
                for (const auto& [id, take] : box.waiting()) send(take);
            } else if (action == "take_saved") {
                box.done(params.value("take_id", std::string()), params.value("refused", false));
            } else if (action == "paint_ack") {
                // Latency probe: the UI reports when it drew an event; relay to all clients.
                send(json{{"type", "paint_ack"}, {"params", params}}.dump());
            } else {
                reply(false, "unknown action");
            }
        } catch (const std::exception& e) {
            reply(false, e.what());
        }
    }

    void tick(bool listening) {
        bool urgent = false;
        audio::MidiEvent m;
        while (eng.midi.pop(m)) {
            if (rec.active && rec.keep) rec.midi.push_back(m);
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
            if (rec.active && rec.keep) rec.chords.push_back(c.frame);
            urgent |= !chord || chord->chord != c.chord;
            chord = c;
        }
        PitchOut p;
        while (pitch_q->pop(p)) {
            if (rec.active && rec.keep) rec.frames.push_back(p);
            // Onsets, releases and another note go out now, not on the tick. Another note is often the
            // same one put right: the first reading of an attack can be off.
            if (p.pitched != was_pitched || (p.pitched && std::abs(p.midi_float - sent_midi) > 0.5f)) urgent = true;
            const bool settled = agreeing >= kSettled;
            agreeing = !p.pitched ? 0 : agreeing && std::abs(p.midi_float - pitch->midi_float) < 0.5f ? std::min(agreeing + 1, kSettled) : 1;
            if ((agreeing >= kSettled) != settled) urgent = true;
            was_pitched = p.pitched;
            pitch = p;
        }
        if (rec.sound) write_sound(false);
        // A jam that plays once stops itself: after the region, one round trip (the mic hears
        // the last note that late) and a moment for that note's release.
        if (rec.active && !rec.loop) {
            const auto c = calibration();
            const auto tail = std::uint64_t((c.state == "done" ? c.round_trip_samples : 0) + std::int64_t(0.4 * sr));
            if (std::int64_t(eng.clock()) >= rec.start_sample + std::int64_t(rec.length + tail)) {
                eng.stop_jam();
                finish_recording("finished");
                urgent = true;
            }
        }
        const auto now = Clock::now();
        if (now >= next_link_check) {  // a USB interface that dropped off and came back gets rewired
            if (eng.reconnect()) {  // a keyboard was unplugged: let go of the notes it held
                for (int n = 0; n < 128; ++n)
                    if (vel[n]) {
                        if (rec.active) rec.midi.push_back({eng.clock(), 0x80, std::uint8_t(n), 0});
                        vel[n] = 0, sustained[n] = false;
                    }
                if (rec.active && pedal) rec.midi.push_back({eng.clock(), 0xB0, 64, 0});
                pedal = false, wheel = mod = 0;
            }
            links = eng.links();
            check_setup(links);
            devices = {{"inputs", json::array()}, {"outputs", json::array()}};
            for (const auto& d : eng.devices(true)) devices["inputs"].push_back({{"name", d.name}, {"ports", d.ports}});
            for (const auto& d : eng.devices(false)) devices["outputs"].push_back({{"name", d.name}, {"ports", d.ports}});
            next_link_check = now + std::chrono::seconds(1);
        }
        if (!urgent && now < next_tick) return;
        next_tick = std::max(next_tick + kTick, now - kTick);
        if (pitch) sent_midi = pitch->midi_float;
        if (!listening) return;

        const auto clk = eng.clock();
        const Calibration cal = calibration();
        std::string kind, key;
        float a4;
        dsp::Layout layout;
        {
            std::lock_guard lk(shared.mu);
            kind = shared.instrument, key = shared.key, a4 = shared.a4, layout = shared.layout;
        }
        const double st = eng.song_time(clk);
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
                const double at = on_sample[n] >= mc ? eng.song_time(on_sample[n] - mc) : -1;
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
            const double aligned = q.sample >= rtt ? eng.song_time(q.sample - rtt) : -1;
            const float peak = eng.take_input_peak();
            in = {{"sample_index", q.sample}, {"rms_db", q.rms_db}, {"peak_db", 20.0f * std::log10(std::max(peak, 1e-6f))}, {"pitched", q.pitched}, {"settled", agreeing >= kSettled}, {"hum_hz", worker.hum_hz.load()},
                  {"freq_hz", q.pitched ? json(q.freq_hz) : json(nullptr)},
                  {"midi_float", q.pitched ? json(q.midi_float) : json(nullptr)},
                  {"cents_offset", q.pitched ? json(q.cents) : json(nullptr)}, {"confidence", q.confidence},
                  {"aligned_song_time_sec", aligned >= 0 ? json(aligned) : json(nullptr)},
                  {"harmonica", q.resolved ? json{{"key", key}, {"layout", dsp::to_string(layout)}, {"hole", q.hole}, {"breath", dsp::to_string(q.breath)},
                                                  {"tab", dsp::tab_text({q.hole, q.breath, q.bend, 0}, layout)},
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
            {"epoch_us", eng.sample_to_epoch_us(clk)},
            {"song_time_sec", st >= 0 ? json(st) : json(nullptr)},
            {"transport_state", !eng.playing() ? "stopped" : st < 0 ? "count_in" : "playing"},
            {"jam", jam},
            {"instrument", {{"kind", kind}, {"key", key}, {"layout", dsp::to_string(layout)}, {"a4", a4}}},
            {"audio_links", {{"mic", links.mic}, {"outputs", links.outputs}, {"mic_port", links.mic_port},
                             {"output_port", links.output_port}, {"input_choice", eng.choice().input_port},
                             {"output_choice", eng.choice().output_device}}},
            {"audio_devices", devices},
            {"audio_input", in},
            {"chord", chord_now},
            {"active_midi_notes", notes},
            {"midi_controls", {{"pitch_bend_cents", wheel * bend_range * 100.0 / 8192.0}, {"bend_range_semitones", bend_range},
                               {"sustain", pedal}, {"modulation", mod}}},
            {"calibration", {{"state", cal.state}, {"source", cal.source}, {"round_trip_samples", cal.round_trip_samples},
                             {"device_uid", setup.uid(sr, eng.buffer_size())},
                             {"device_name", links.mic ? setup.mic : ""},
                             {"round_trip_ms", double(cal.round_trip_samples) * 1000.0 / sr}, {"spread_ms", cal.spread_ms},
                             {"bursts_detected", cal.detected}, {"bursts_attempted", cal.attempts}, {"error", cal.error},
                             {"reported_ms", double(eng.reported_capture_latency() + eng.reported_playback_latency()) * 1000.0 / sr}}},
            {"stats", {{"buffer_size", eng.buffer_size()}, {"input_drops", eng.input_drops()}, {"midi_drops", eng.midi_drops()},
                       {"lost_samples", eng.lost_samples()}, {"late_samples", eng.late_samples()},
                       {"limited_periods", eng.limited_periods()}, {"output_muted", eng.output_muted()}}},
        };
        send(frame.dump());
    }
};

LiveSession::LiveSession(audio::EngineCore& eng, const Options& opt, Send send, Load load)
    : impl_(std::make_unique<Impl>(eng, opt, std::move(send), std::move(load))) {}
LiveSession::~LiveSession() = default;
void LiveSession::command(std::string_view json) { impl_->command(json); }
void LiveSession::tick(bool listening) { impl_->tick(listening); }
void LiveSession::finish() { impl_->finish_recording("stopped"); }

}  // namespace f0craft::session
