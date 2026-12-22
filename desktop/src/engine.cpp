#include "engine.hpp"

#include "sound_card.hpp"

#include "audio/load_stereo.hpp"
#include "session/live_session.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace f0craft::desk {

using nlohmann::json;
using Steady = std::chrono::steady_clock;

// --silent: a thread in place of the sound card, through Tracktion's hosted device. The microphone hears
// what is played, 20 ms later.
struct Pretend {
    explicit Pretend(te::Engine& e) : io(e.getDeviceManager().getHostedAudioDeviceInterface()) {
        io.initialise({.sampleRate = 48000, .blockSize = kN, .useMidiDevices = false, .inputChannels = 2, .outputChannels = 2});
        io.prepareToPlay(48000, kN);
        e.getDeviceManager().dispatchPendingUpdates();
    }
    ~Pretend() { stop = true, thread.join(); }
    void start() { thread = std::thread([this] { play(); }); }
    void play() {
        juce::AudioBuffer<float> b(2, kN);
        juce::MidiBuffer m;
        std::array<float, kDelay> air{};
        std::size_t at = 0;
        for (auto next = Steady::now(); !stop; std::this_thread::sleep_until(next += std::chrono::microseconds(5333))) {
            for (int i = 0; i < kN; ++i) b.setSample(0, i, air[(at + std::size_t(i)) % kDelay]), b.setSample(1, i, b.getSample(0, i));
            m.clear(), io.processBlock(b, m);
            for (int i = 0; i < kN; ++i) air[(at + std::size_t(i)) % kDelay] = 0.5f * (b.getSample(0, i) + b.getSample(1, i));
            at += kN;
        }
    }
    static constexpr int kN = 256;
    static constexpr std::size_t kDelay = 960;
    te::HostedAudioDeviceInterface& io;
    std::atomic<bool> stop{false};
    std::thread thread;
};

namespace {

std::string text(const json& j, const char* k) { const auto it = j.find(k); return it != j.end() && it->is_string() ? it->get<std::string>() : ""; }
double number(const json& j, const char* k, double none = 0) { const auto it = j.find(k); return it != j.end() && it->is_number() ? it->get<double>() : none; }

std::shared_ptr<const Telemetry> read(const json& m) {
    auto t = std::make_shared<Telemetry>();
    t->received = Steady::now();
    const double sr = t->sample_rate = number(m, "sample_rate", 48000);
    t->clock = number(m, "sample_clock") / sr, t->state = text(m, "transport_state");
    if (const auto& j = m["jam"]; j.is_object()) {
        Telemetry::Jam x{j["loop"], j["finished"], j["region_start_sec"], j["region_end_sec"], j["elapsed_sec"], j["bpm"], j["playback_rate"], j["pass"], {}, {}};
        if (const auto& tag = j["tag"]; tag.is_object()) x.kind = text(tag, "kind"), x.track_id = text(tag, "track_id");
        // Where the song is, as Tracktion plays it: the jam's own count goes over to a new speed a moment later.
        if (const auto& st = m["song_time_sec"]; st.is_number() && x.elapsed >= 0) {
            const double in = st.get<double>() - x.from, len = x.to - x.from;
            x.elapsed = in + (x.loop && len > 0 ? std::round((x.elapsed - in) / len) * len : 0);
        }
        t->jam = x;
    }
    if (const auto& a = m["audio_input"]; a.is_object()) {
        Telemetry::Input i;
        i.at = number(a, "sample_index") / sr, i.rms_db = number(a, "rms_db"), i.peak_db = number(a, "peak_db");
        i.pitched = a["pitched"], i.settled = a["settled"], i.hz = number(a, "freq_hz"), i.midi = number(a, "midi_float"), i.cents = number(a, "cents_offset");
        if (a["aligned_song_time_sec"].is_number()) i.song_time = a["aligned_song_time_sec"].get<double>();
        if (const auto& h = a["harmonica"]; h.is_object())
            i.harp = Harp{h["hole"], text(h, "breath") == "draw", h["bend_semitones"], h["ambiguous"], h["guided"]}, i.state = text(h, "state");
        t->input = i;
    }
    if (const auto& c = m["chord"]; c.is_object())
        t->chord = Telemetry::Chord{text(c, "symbol"), text(c, "root"), text(c, "quality"), text(c["alternative"], "symbol"), number(c, "confidence"), number(c["alternative"], "confidence"), number(c, "sample_index") / sr};
    for (const auto& n : m["active_midi_notes"])
        t->keys.push_back({n["note"], n["velocity"], number(n, "on_sample") / sr, n["song_time_sec"].is_number() ? std::optional(n["song_time_sec"].get<double>()) : std::nullopt, n["sustained"]});
    t->bend_cents = number(m["midi_controls"], "pitch_bend_cents"), t->pedal = m["midi_controls"]["sustain"];
    const auto& c = m["calibration"];
    t->calibration = {text(c, "state"), text(c, "source"), text(c, "device_uid"), text(c, "device_name"), text(c, "error"), number(c, "round_trip_ms"), number(c, "spread_ms"), number(c, "reported_ms"),
                      c["bursts_detected"], c["bursts_attempted"]};
    const auto& l = m["audio_links"];
    t->mic = l["mic"], t->outputs = l["outputs"], t->mic_port = text(l, "mic_port"), t->output_port = text(l, "output_port");
    t->input_choice = text(l, "input_choice"), t->output_choice = text(l, "output_choice");
    for (const auto& d : m["audio_devices"]["inputs"]) t->inputs.push_back({d["name"], d["ports"]});
    for (const auto& d : m["audio_devices"]["outputs"]) t->outputs_found.push_back({d["name"], d["ports"]});
    const auto& s = m["stats"];
    t->buffer = s["buffer_size"], t->dropped_audio = s["input_drops"], t->dropped_midi = s["midi_drops"], t->limited = s["limited_periods"], t->muted = s["output_muted"];
    return t;
}

}  // namespace

double Telemetry::Jam::song_time() const {
    const double len = to - from, e = std::max(0.0, elapsed);
    return from + (loop && len > 0 ? std::fmod(e, len) : std::min(e, len));
}
std::optional<Telemetry::Jam> Telemetry::jam_now() const {
    auto j = jam;
    if (j) j->elapsed += std::min(0.1, std::chrono::duration<double>(Steady::now() - received).count()) * j->rate;
    return j;
}

Engine::Engine(Options o) : opt_(std::move(o)) {
    auto& e = *opt_.sound;
    if (opt_.silent) card_ = std::make_unique<Pretend>(e);
    else {
#ifdef __linux__
        setenv("PIPEWIRE_LATENCY", "256/48000", 0);
#endif
        e.getDeviceManager().initialise(2, 2);
        sound_card_ = std::make_unique<SoundCard>(e.getDeviceManager().deviceManager);
        sound_card_->use(opt_.input, opt_.output);
    }
    ears_ = std::make_unique<Ears>(e, sound_card_.get());  // after the device opened: it starts at the device's rate
    if (card_) card_->start();
    thread_ = std::thread([this] { run(); });
}
Engine::~Engine() {
    stop_ = true, wake_.notify_one(), thread_.join();
    ears_.reset(), card_.reset();
}

void Engine::look_at_devices() { if (sound_card_) sound_card_->look(); }

void Engine::send(const std::string& action, json params) {
    {
        std::lock_guard lk(mu_);
        commands_.push_back(json{{"type", "command"}, {"action", action}, {"params", std::move(params)}}.dump());
    }
    wake_.notify_one();
}
std::shared_ptr<const Telemetry> Engine::now() const { std::lock_guard lk(mu_); return now_; }
std::string Engine::trouble() const { std::lock_guard lk(mu_); return trouble_; }
std::vector<Telemetry::Key> Engine::pressed() {
    std::lock_guard lk(mu_);
    std::vector<Telemetry::Key> out;
    for (const auto& [id, k] : pressed_) out.push_back(k);
    pressed_.clear();
    return out;
}

void Engine::run() {
    const auto said = [this](const std::string& s) {
        auto m = json::parse(s, nullptr, false);
        const auto type = m.is_object() ? text(m, "type") : "";
        if (type == "telemetry") {
            auto t = read(m);
            std::lock_guard lk(mu_);
            for (const auto& k : t->keys) pressed_[{k.on, k.note}] = k;
            now_ = std::move(t);
        } else if (type == "session_take") opt_.take(std::move(m));
        else if (type == "command_result") opt_.result(std::move(m));
    };
    // JUCE opens the device again itself when it comes back.
    session::LiveSession live(*ears_, {.takes = opt_.takes}, said, audio::load_stereo);
    { std::lock_guard lk(mu_); commands_.clear(), trouble_.clear(); }
    opt_.connected();
    while (!stop_) {
        std::vector<std::string> todo;
        {
            std::unique_lock lk(mu_);
            wake_.wait_for(lk, std::chrono::milliseconds(1), [&] { return stop_ || !commands_.empty(); });
            todo.swap(commands_);
        }
        for (const auto& c : todo) live.command(c);
        live.tick(true);
    }
    live.finish();  // closed while a song played: its take waits in the folder
}

}  // namespace f0craft::desk
