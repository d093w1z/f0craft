// LiveSession on an engine that is fed by hand: the reference pitch, and when a note counts as settled.
#include "session/live_session.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <thread>
#include <unistd.h>

using namespace f0craft;
using nlohmann::json;

struct HandEngine : audio::EngineCore {
    std::int64_t sample_to_epoch_us(std::uint64_t) const override { return 0; }
    std::uint32_t reported_capture_latency() const override { return 0; }
    std::uint32_t reported_playback_latency() const override { return 0; }
    Links links() const override { return {}; }
    bool reconnect() override { return false; }
    std::vector<Device> devices(bool) const override { return {}; }
    void use_audio(const std::string&, const std::string&) override {}
    Choice choice() const override { return {}; }
    void hear(float hz, int periods) {
        float in[256], l[256], r[256];
        for (int p = 0; p < periods; ++p) {
            for (auto& x : in) x = hz > 0 ? 0.3f * std::sin(phase += 2 * std::numbers::pi_v<float> * hz / 48000) : 0.0f;
            const auto t0 = clock();
            begin(256, 0);
            run(t0, in, l, r, 256);
            played.insert(played.end(), l, l + 256);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }
    // As the sound card does it: a period every 5.3 ms, whatever the session is busy with.
    void run_alone(std::atomic<bool>& stop) {
        auto next = std::chrono::steady_clock::now();
        float in[256]{}, l[256], r[256];
        while (!stop) {
            const auto t0 = clock();
            begin(256, 0);
            run(t0, in, l, r, 256);
            played.insert(played.end(), l, l + 256);
            std::this_thread::sleep_until(next += std::chrono::microseconds(5333));
        }
    }
    void skip(std::uint64_t n) { begin(256, n); float l[256], r[256], in[256]{}; run(clock() + n, in, l, r, 256); }
    float phase = 0;
    std::vector<float> played;
};

int main() {
    HandEngine eng;
    std::vector<json> said;
    const auto folder = std::filesystem::temp_directory_path() / ("f0craft-test-" + std::to_string(getpid()));
    session::LiveSession s(eng, {.takes = folder}, [&](const std::string& m) { said.push_back(json::parse(m)); },
                           [](const std::string& path, std::uint32_t) {  // any file: half a second of the same; or a tone
                               std::vector<float> x(path == "tone.wav" ? 2 * 48000 * 30 : 48000, 0.25f);
                               if (path == "tone.wav") for (std::size_t i = 0; i < x.size(); ++i) x[i] *= float(std::sin(2 * std::numbers::pi * 330 * double(i / 2) / 48000));
                               return x;
                           });
    auto command = [&](const char* text) {
        said.clear();
        s.command(text);
        return said.back()["ok"].get<bool>();
    };
    auto hear = [&](float hz, int periods) {
        for (int i = 0; i < periods; ++i) eng.hear(hz, 1), s.tick(true);
    };
    assert(!command(R"({"type":"command","action":"set_instrument","params":{"kind":"melodic","a4":300}})"));
    assert(command(R"({"type":"command","action":"set_instrument","params":{"kind":"melodic","a4":442}})"));
    assert(command(R"({"type":"command","action":"set_instrument","params":{"kind":"piano","a4":442}})"));
    hear(0, 30);
    hear(442, 40);
    // A pitch is reported at once, but as not settled; then it is, and is an A in tune with the A it was given.
    const json *first = nullptr, *last = nullptr;
    for (const auto& m : said)
        if (m["type"] == "telemetry" && m["audio_input"].is_object() && m["audio_input"]["pitched"] == true) {
            if (!first) first = &m["audio_input"];
            last = &m["audio_input"];
        }
    assert(first && (*first)["settled"] == false && (*last)["settled"] == true);
    assert(std::abs((*last)["midi_float"].get<double>() - 69) < 0.02);

    // A metronome in three, 400 beats a minute: every third click is higher, also where the loop begins again.
    eng.played.clear();
    assert(command(R"({"type":"command","action":"start_jam","params":{"duration_sec":0.9,"loop":true,"bpm":400,"beats_per_bar":3,"metronome_enabled":true,"count_in":false}})"));
    hear(0, 640);
    const auto& x = eng.played;
    std::vector<int> crossings;  // of each click
    for (std::size_t i = 0; i < x.size(); ++i)
        if (x[i] != 0) {
            int n = 0;
            for (std::size_t k = i + 1; k < i + 470; ++k) n += k < x.size() && x[k] * x[k - 1] < 0;
            crossings.push_back(n), i += 2400;
        }
    assert(crossings.size() >= 15);
    for (std::size_t i = 0; i < 15; ++i) assert((crossings[i] > 35) == (i % 3 == 0));
    assert(command(R"({"type":"command","action":"stop_jam"})"));

    // Song notes played by the engine at half speed: an A from 0.1 s of the song sounds from 0.2 s, at its own pitch.
    eng.played.clear();
    assert(command(R"({"type":"command","action":"start_jam","params":{"playback_rate":0.5,"synth":{"backing":[],"part":[[69,0.1,0.2,90]]}}})"));
    hear(0, 130);
    assert(command(R"({"type":"command","action":"stop_jam"})"));
    const auto on = std::size_t(std::find_if(x.begin(), x.end(), [](float v) { return std::abs(v) > 1e-3f; }) - x.begin());
    assert(std::abs(double(on) - 0.3 * 48000) < 600);
    int up = 0;
    for (std::size_t i = on + 4800; i < on + 4800 + 9600; ++i) up += x[i - 1] < 0 && x[i] >= 0;
    assert(std::abs(up - 88) <= 1);  // 0.2 s of 440 Hz

    // A recording with the part beside it: the first is the file, the second can be turned down by itself.
    assert(command(R"({"type":"command","action":"set_mix","params":{"recording":1,"part":0}})"));
    eng.played.clear();
    assert(command(R"({"type":"command","action":"start_jam","params":{"audio_path":"x.wav","synth":{"backing":[],"part":[[69,0.1,0.2,90]]}}})"));
    hear(0, 60);
    assert(command(R"({"type":"command","action":"stop_jam"})"));
    assert(std::count_if(x.begin(), x.end(), [](float v) { return std::abs(v - 0.25f * 0.8f) < 1e-3f; }) > 9000);
    assert(command(R"({"type":"command","action":"set_mix","params":{"recording":1,"part":1}})"));

    // A take with its sound: the file begins where the jam did plus the round trip, and a dropout leaves the rest in place.
    assert(command(R"({"type":"command","action":"set_calibration","params":{"round_trip_samples":960}})"));
    const auto begin = eng.clock();
    assert(command(R"({"type":"command","action":"start_jam","params":{"duration_sec":10,"record_sound":true,"tag":{"kind":"free"}}})"));
    hear(0, 40);
    eng.skip(5000);
    hear(0, 40);
    const auto note = eng.clock();
    hear(442, 80);
    said.clear();
    s.command(R"({"type":"command","action":"stop_jam"})");
    const auto take = said.at(0);
    assert(take["type"] == "session_take" && take["takes"]["audio"]["notes"].size() == 1);
    std::ifstream in(take["sound_path"].get<std::string>(), std::ios::binary);
    const std::string wav(std::istreambuf_iterator<char>(in), {});
    std::uint32_t bytes;
    std::memcpy(&bytes, wav.data() + 40, 4);
    assert(wav.size() == 44 + bytes && bytes > 70'000);
    std::size_t at = 0;
    for (std::int16_t v = 0; !v; ++at) std::memcpy(&v, wav.data() + 44 + 2 * at, 2);
    // The jam starts 0.1 s after the command, give or take the period the engine was in.
    assert(std::abs(double(note) - double(begin + 4800 + 960) - double(at)) < 600);

    // Another speed while it plays: heard within 100 ms, no gap, and the take so far is handed in.
    for (const bool loop : {false, true}) {
        eng.played.clear();
        eng.played.reserve(48000 * 20);
        std::atomic<bool> done{false};
        const auto base = eng.clock();
        const auto late = eng.late_samples();
        std::thread card([&] { eng.run_alone(done); });
        const auto wait = [&](int ms) { for (int i = 0; i < ms / 5; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5)), s.tick(true); };
        assert(command(loop ? R"({"type":"command","action":"start_jam","params":{"audio_path":"tone.wav","loop":true,"loop_start_sec":1,"loop_end_sec":2.2,"tag":{"kind":"song"}}})"
                            : R"({"type":"command","action":"start_jam","params":{"audio_path":"tone.wav","tag":{"kind":"song"}}})"));
        wait(800);
        for (const double rate : {0.5, 1.25, 0.75}) {
            const auto before = eng.song_time(eng.clock());
            said.clear();
            const auto asked = eng.clock();
            s.command(json{{"type", "command"}, {"action", "set_speed"}, {"params", {{"playback_rate", rate}}}}.dump());
            const double took = double(eng.clock() - asked) / 48;
            assert(said.back()["ok"] == true && said.front()["type"] == "session_take" && said.front()["reason"] == "speed");
            const double start = said.front()["jam"]["start_sec"], end = said.front()["jam"]["end_sec"];
            assert(end > start && (loop || std::abs(end - before) < 0.15));
            assert(took < 70);
            wait(100);
            const auto c0 = eng.clock();
            const double t0 = eng.song_time(c0);
            wait(300);
            const auto c1 = eng.clock();
            double moved = eng.song_time(c1) - t0;
            if (loop && moved < 0) moved += 1.2;
            assert(std::abs(moved - double(c1 - c0) / 48000 * rate) < 1e-3);
            std::printf("to %.2fx in %.0f ms\n", rate, took);
        }
        said.clear();
        s.command(R"({"type":"command","action":"stop_jam"})");
        done = true;
        card.join();
        assert(said.front()["jam"]["playback_rate"] == 0.75 && eng.late_samples() == late);
        // No gap and no jump in loudness anywhere between the first sound and the last.
        const auto& p = eng.played;
        const auto from = std::size_t(eng.clock() - base) - p.size() + 48 * 250, to = p.size() - 48 * 150;
        for (std::size_t i = from; i + 480 < to; i += 480) {
            float peak = 0;
            for (std::size_t k = i; k < i + 480; ++k) peak = std::max(peak, std::abs(p[k]));
            assert(peak > 0.08f && peak < 0.35f);
        }
    }
    std::filesystem::remove_all(folder);
    std::puts("ok");
}
