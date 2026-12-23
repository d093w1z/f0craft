// The response times of docs/DESKTOP_PLAN.md as a test: a thread plays the card, a block every 2.7 ms, and
// a song of 10 parts with 10,000 notes is opened, played, sped up and edited. With F0CRAFT_UNTIMED it only prints.
#include "project.hpp"

#include <atomic>
#include <cstdio>
#include <thread>

using namespace f0craft;
using namespace f0craft::desk;

constexpr double kRate = 48000;
constexpr int kBlock = 128;

static int failures = 0;
#define CHECK(x) ((x) ? void() : (++failures, void(std::printf("FAILED line %d: %s\n", __LINE__, #x))))
static const bool kTimed = !std::getenv("F0CRAFT_UNTIMED");

struct Card {
    explicit Card(te::Engine& e) : io(e.getDeviceManager().getHostedAudioDeviceInterface()) {
        io.initialise({.sampleRate = kRate, .blockSize = kBlock, .useMidiDevices = false, .inputChannels = 2, .outputChannels = 2});
        io.prepareToPlay(kRate, kBlock);
        e.getDeviceManager().dispatchPendingUpdates();
        out.reserve(std::size_t(kRate) * 100), took.reserve(100'000), done.reserve(100'000);
        thread = std::thread([this] { run(); });
    }
    ~Card() { stop = true, thread.join(); }
    void run() {
        juce::AudioBuffer<float> b(2, kBlock);
        juce::MidiBuffer m;
        auto next = std::chrono::steady_clock::now();
        while (!stop) {
            b.clear(), m.clear();
            const auto t0 = std::chrono::steady_clock::now();
            io.processBlock(b, m);
            const auto t1 = std::chrono::steady_clock::now();
            took.push_back(std::chrono::duration<float, std::milli>(t1 - t0).count()), done.push_back(t1);
            out.insert(out.end(), b.getReadPointer(0), b.getReadPointer(0) + kBlock);
            now = out.size();
            std::this_thread::sleep_until(next += std::chrono::nanoseconds(std::int64_t(1e9 * kBlock / kRate)));
        }
    }
    float worst(std::size_t from) const { return *std::max_element(took.begin() + long(from / kBlock), took.begin() + long(now / kBlock)); }
    te::HostedAudioDeviceInterface& io;
    std::vector<float> out, took;
    std::vector<std::chrono::steady_clock::time_point> done;
    std::atomic<std::size_t> now{0};
    std::atomic<bool> stop{false};
    std::thread thread;
};

static void wait(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }
static double since(std::chrono::steady_clock::time_point t) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); }

static umds::Track part(const std::string& id, int notes, double every) {
    umds::Track t{.track_id = id, .role = "melody", .instrument = "x", .provenance = "algorithmic", .algorithm = "basic_pitch"};
    for (int i = 0; i < notes; ++i)
        t.notes.push_back({.note_id = id + std::to_string(i), .pitch_midi = 48 + i % 30, .start_sec = i * every, .duration_sec = every * .9, .velocity = 80, .confidence = 0.5});
    return t;
}

int main() {
    const juce::ScopedJuceInitialiser_GUI juce_;
    std::setvbuf(stdout, nullptr, _IOLBF, 4096);
    te::Engine engine(std::make_unique<te::PropertyStorage>("f0craft-speed"), nullptr, std::make_unique<Behaviour>());
    Card card(engine);
    engine.getDeviceManager().rescanMidiDeviceList();
    wait(300);

    Song song{{"s", "Big", ""}, {}};
    song.doc.metadata.duration_sec = 200;
    song.doc.global_analysis.tempo = umds::Tempo{.bpm = 100};
    for (int p = 0; p < 10; ++p) song.doc.tracks.push_back(part("part" + std::to_string(p) + "_", 1000, 0.2));

    // As the application has them, made at its start.
    const auto waves = te::BandlimitedWaveLookupTables::getLookupTables(engine.getDeviceManager().getSampleRate());
    auto t = std::chrono::steady_clock::now();
    auto pr = Project::from_song(engine, song);
    const double opened = since(t);
    std::printf("open 10,000 notes: %.0f ms\n", opened);
    CHECK(!kTimed || opened < 200);
    wait(300);

    // Play until there is sound.
    double slowest = 0;
    for (int k = 0; k < 5; ++k) {
        pr->go_to(10 * k), wait(200);
        const auto from = card.now.load();
        const auto asked = std::chrono::steady_clock::now();
        pr->play(), wait(250);
        double at = 1e9;
        for (std::size_t i = from; i < card.now; ++i)
            if (std::abs(card.out[i]) > 1e-4f) { at = std::chrono::duration<double, std::milli>(card.done[i / kBlock] - asked).count(); break; }
        slowest = std::max(slowest, at);
        pr->stop(), wait(600);
    }
    std::printf("Play to sound: at most %.0f ms\n", slowest);
    CHECK(!kTimed || slowest < 50);

    // A new speed, while it plays, and the blocks meanwhile.
    pr->go_to(0), pr->play(), wait(300);
    const auto from = card.now.load();
    double speed_ms = 0;
    for (const double rate : {0.5, 1.25, 1.0}) {
        t = std::chrono::steady_clock::now();
        pr->set_speed(rate);
        speed_ms = std::max(speed_ms, since(t));
        wait(500);
    }
    wait(2000);
    const float block = card.worst(from);
    std::printf("new speed: %.0f ms; slowest block of %.2f ms: %.2f ms\n", speed_ms, 1000 * kBlock / kRate, block);
    CHECK(!kTimed || speed_ms < 100);
    CHECK(!kTimed || block < 1000 * kBlock / kRate);
    pr->stop(), wait(200);

    // 1,000 notes moved, and taken back.
    auto& seq = pr->parts[0].clip->getSequence();
    auto& um = pr->edit->getUndoManager();
    um.beginNewTransaction();
    t = std::chrono::steady_clock::now();
    for (auto* n : seq.getNotes()) n->setStartAndLength(n->getStartBeat() + te::BeatDuration::fromBeats(1), n->getLengthBeats(), &um);
    const double moved = since(t);
    t = std::chrono::steady_clock::now();
    um.undo();
    const double undone = since(t);
    std::printf("1,000 notes: moved in %.0f ms, undone in %.0f ms\n", moved, undone);
    CHECK(seq.getNumNotes() == 1000);
    CHECK(!kTimed || (moved < 50 && undone < 50));

    pr.reset();
    std::puts(failures ? "FAILED" : "ok");
    return failures != 0;
}
