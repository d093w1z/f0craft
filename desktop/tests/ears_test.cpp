// Our engine listening on Tracktion's connection: a MIDI part plays a loop of four tones, what comes out
// goes back into the input one period later, and the take's onsets land on the song's notes.
#include "ears.hpp"
#include "session/live_session.hpp"

#include <nlohmann/json.hpp>

#include <cassert>
#include <cmath>
#include <cstdio>
#include <thread>

using namespace f0craft;
using namespace f0craft::desk;
using nlohmann::json;

constexpr double kRate = 48000, kLoop = 2;  // song seconds
constexpr int kBlock = 128;
constexpr double kHop = 256;  // the pitch tracker's
constexpr double kOnsets[] = {0.25, 0.75, 1.25, 1.75};
constexpr int kPitches[] = {57, 62, 66, 69};

struct Card {
    explicit Card(te::Engine& e) : io(e.getDeviceManager().getHostedAudioDeviceInterface()) {
        io.initialise({.sampleRate = kRate, .blockSize = kBlock, .useMidiDevices = false, .inputChannels = 2, .outputChannels = 2});
        io.prepareToPlay(kRate, kBlock);
        e.getDeviceManager().dispatchPendingUpdates();
    }
    void start() { played.reserve(std::size_t(kRate) * 60), thread = std::thread([this] { run(); }); }
    ~Card() { stop = true, thread.join(); }
    void run() {
        juce::AudioBuffer<float> b(2, kBlock);
        juce::MidiBuffer m;
        std::vector<float> heard(kBlock, 0.0f);
        auto next = std::chrono::steady_clock::now();
        while (!stop) {
            for (int c = 0; c < 2; ++c) b.copyFrom(c, 0, heard.data(), kBlock);  // what was played the period before
            io.processBlock(b, m);
            for (int i = 0; i < kBlock; ++i) heard[std::size_t(i)] = 0.5f * (b.getSample(0, i) + b.getSample(1, i));
            if (played.size() + kBlock <= played.capacity()) played.insert(played.end(), heard.begin(), heard.end()), now = played.size();
            std::this_thread::sleep_until(next += std::chrono::nanoseconds(std::int64_t(0.5e9 * kBlock / kRate)));  // twice as fast as a sound card
        }
    }
    te::HostedAudioDeviceInterface& io;
    std::vector<float> played;  // sample i was played at master sample i: the first period is Ears' first
    std::atomic<std::size_t> now{0};
    std::atomic<bool> stop{false};
    std::thread thread;
};

static void wait(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }
template <class F, class D = void (*)()> static void until(F done, const char* what, D why = [] {}) {
    for (int i = 0; !done(); ++i) {
        if (i == 5000) std::printf("waited 10 s for %s\n", what), why();
        assert(i < 5000);
        wait(2);
    }
}

// How late the take's latest onset is in ms, and how many notes came after the first loop.
static std::pair<double, int> take(te::Engine& engine, Card& card, Ears& ears, session::LiveSession& live, std::vector<json>& said, double rate) {
    std::printf("take at rate %.2f\n", rate);
    auto pr = Project::empty(engine, 120);
    pr->add_midi_track("Tones");
    auto& clip = *pr->parts[0].clip;
    for (int i = 0; i < 4; ++i) clip.getSequence().addNote(kPitches[i], te::BeatPosition::fromBeats(kOnsets[i] * 2), te::BeatDuration::fromBeats(0.6), 100, 0, nullptr);
    pr->set_speed(rate);
    clip.setEnd(te::TimePosition::fromSeconds(30), false);
    pr->loop(0, kLoop);
    ears.follow(pr.get());
    wait(400);  // Tracktion restarts its playback after a tempo or loop change, a moment later on a coarse timer
    pr->play(0.0);
    until([&] { return ears.song_time(ears.clock()) >= 0; }, "the transport", [&] {
        auto& tr = pr->edit->getTransport();
        std::printf("waited: loop %d %.2f-%.2f; tracktion playing %d at %.3f; ears playing %d clock %llu song %.3f; device %d\n", int(tr.looping.get()), tr.getLoopRange().getStart().inSeconds(), tr.getLoopRange().getEnd().inSeconds(), int(tr.isPlaying()), tr.getPosition().inSeconds(),
                    int(ears.playing()), (unsigned long long)ears.clock(), ears.song_time(ears.clock()), int(tr.getCurrentPlaybackContext() != nullptr));
        tr.play(false), wait(1500);
        std::printf("waited: played again, tracktion playing %d at %.3f; ears song %.3f\n", int(tr.isPlaying()), tr.getPosition().inSeconds(), ears.song_time(ears.clock()));
        pr->stop(), pr->play(0.0), wait(1500);
        std::printf("waited: stopped and played, tracktion playing %d at %.3f; ears song %.3f\n", int(tr.isPlaying()), tr.getPosition().inSeconds(), ears.song_time(ears.clock()));
    });
    said.clear();
    live.command(json{{"type", "command"}, {"action", "start_jam"},
                      {"params", {{"duration_sec", kLoop}, {"loop_end_sec", kLoop}, {"loop", true}, {"playback_rate", rate}, {"tag", {{"test", true}}}}}}.dump());
    const auto from = ears.clock();
    for (; ears.clock() < from + std::uint64_t(2.6 * kLoop / rate * kRate);) live.tick(false), wait(1);
    // Where each tone begins in what was played, to the sample: song time there is the note's.
    double slip = 0;
    int tones = 0;
    for (std::size_t i = from, quiet = 0, end = card.now; i < end; ++i) {
        if (std::abs(card.played[i]) < 1e-6f) { ++quiet; continue; }
        if (quiet > 2400) {
            const double t = ears.song_time(i);
            double err = 1e9;
            for (double o : kOnsets) err = std::abs(t - o) < std::abs(err) ? t - o : err;
            const double take_clock = ears.audio::EngineCore::song_time(i);  // the jam's, which places the take
            slip = std::max({slip, 1000 * std::abs(err), 1000 * std::abs(take_clock - t)}), ++tones;
        }
        quiet = 0;
    }
    std::printf("  %.2fx: %d tones begin at most %.2f ms from their song time\n", rate, tones, slip);
    assert(tones >= 8 && slip < 0.05);  // a sample is 0.02 ms; a period off would be 2.7
    live.command(R"({"type":"command","action":"stop_jam","params":{}})");
    pr->stop();
    ears.follow(nullptr);

    double worst = 0;
    int later = 0, n = 0;
    for (const auto& m : said) {
        if (m["type"] != "session_take") continue;
        for (const auto& note : m["takes"]["audio"]["notes"]) {
            const double at = note["start_sec"], pass = std::floor(at / kLoop), in = at - pass * kLoop;
            double err = 1e9;
            for (double o : kOnsets) err = std::abs(in - o) < std::abs(err) ? in - o : err;
            // The tracker dates a note by frames a hop (5.3 ms) apart, the first one at least a hop after it began.
            assert(err > -0.005 && err < 0.005 + 2 * kHop / kRate);
            worst = std::max(worst, 1000 * err), ++n, later += pass >= 1;
        }
    }
    assert(n >= 6);
    return {worst, later};
}

int main() {
    const juce::ScopedJuceInitialiser_GUI juce_;
    std::setvbuf(stdout, nullptr, _IOLBF, 4096);
    te::Engine engine(std::make_unique<te::PropertyStorage>("f0craft-ears-test"), nullptr, std::make_unique<Behaviour>());
    Card card(engine);
    Ears ears(engine);
    card.start();
    std::vector<json> said;
    session::LiveSession live(ears, {.instrument = "keyboard"}, [&](const std::string& s) { said.push_back(json::parse(s)); },
                              [](const std::string&, std::uint32_t) -> std::vector<float> { throw std::runtime_error("no recordings here"); });
    live.command(json{{"type", "command"}, {"action", "set_calibration"}, {"params", {{"round_trip_samples", kBlock}}}}.dump());
    until([&] { return ears.clock() >= 4 * kBlock; }, "the callback");
    for (double rate : {1.0, 0.5}) {
        const auto [worst, later] = take(engine, card, ears, live, said, rate);
        std::printf("speed %.2f: the take's onsets at most %.1f ms late, %d after a loop\n", rate, worst, later);
        assert(later >= 3);
    }
    std::puts("ears: passed");
}
