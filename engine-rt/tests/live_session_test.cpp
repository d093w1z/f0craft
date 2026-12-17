// LiveSession on an engine that is fed by hand: the reference pitch, and when a note counts as settled.
#include "session/live_session.hpp"

#include <nlohmann/json.hpp>

#include <cassert>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <thread>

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
    float phase = 0;
    std::vector<float> played;
};

int main() {
    HandEngine eng;
    std::vector<json> said;
    session::LiveSession s(eng, {}, [&](const std::string& m) { said.push_back(json::parse(m)); }, {});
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
    std::puts("ok");
}
