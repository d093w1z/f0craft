// A long run on the hosted device in real time: 12 tracks with effects, two armed and recording, looping.
// F0CRAFT_SOAK_MIN minutes (default 0.2; the two hours are 120). Fails on a block that took longer than
// its time, on samples the card lost, or on memory that grows by more than the recording.
#include "ears.hpp"
#include "recorder.hpp"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <thread>

using namespace f0craft;
using namespace f0craft::desk;

constexpr double kRate = 48000;
constexpr int kBlock = 128;

struct Card {
    explicit Card(te::Engine& e) : io(e.getDeviceManager().getHostedAudioDeviceInterface()) {
        io.initialise({.sampleRate = kRate, .blockSize = kBlock, .useMidiDevices = false, .inputChannels = 2, .outputChannels = 2});
        io.prepareToPlay(kRate, kBlock);
        e.getDeviceManager().dispatchPendingUpdates();
        thread = std::thread([this] { run(); });
    }
    ~Card() { stop = true, thread.join(); }
    void run() {
        juce::AudioBuffer<float> b(2, kBlock);
        juce::MidiBuffer m;
        const auto period = std::chrono::nanoseconds(std::int64_t(1e9 * kBlock / kRate));
        auto next = std::chrono::steady_clock::now();
        std::uint64_t s = 0;
        while (!stop) {
            for (int i = 0; i < kBlock; ++i) b.setSample(0, i, 0.3f * std::sin(float(s + std::uint64_t(i)) * 0.058f)), b.setSample(1, i, b.getSample(0, i));
            s += kBlock;
            const auto t0 = std::chrono::steady_clock::now();
            io.processBlock(b, m);
            const float ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
            if (ms > worst) worst = ms;
            if (ms > 1000.0f * kBlock / kRate) ++late;
            blocks++;
            std::this_thread::sleep_until(next += period);
        }
    }
    te::HostedAudioDeviceInterface& io;
    std::atomic<float> worst{0};
    std::atomic<std::uint64_t> late{0}, blocks{0};
    std::atomic<bool> stop{false};
    std::thread thread;
};

static void wait(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

static double rss_mb() {
    std::ifstream f("/proc/self/statm");
    long size = 0, resident = 0;
    f >> size >> resident;
    return double(resident) * double(sysconf(_SC_PAGESIZE)) / 1048576.0;
}

int main() {
    const juce::ScopedJuceInitialiser_GUI juce_;
    std::setvbuf(stdout, nullptr, _IOLBF, 4096);
    const char* env = std::getenv("F0CRAFT_SOAK_MIN");
    const double minutes = env ? std::atof(env) : 0.2;
    te::Engine engine(std::make_unique<te::PropertyStorage>("f0craft-soak-test"), nullptr, std::make_unique<Behaviour>());
    Card card(engine);
    Ears ears(engine);
    wait(500);
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("f0craft-soak-test");
    dir.deleteRecursively();

    auto pr = Project::empty(engine, 120);
    for (int k = 0; k < 10; ++k) {
        umds::Track t{.track_id = "t" + std::to_string(k) + "_", .role = "melody", .instrument = "x", .provenance = "algorithmic", .algorithm = "basic_pitch"};
        for (int i = 0; i < 32; ++i)
            t.notes.push_back({.note_id = t.track_id + std::to_string(i), .pitch_midi = 48 + (i * 3 + k) % 24, .start_sec = i * 0.25, .duration_sec = 0.2, .velocity = 80, .confidence = 0.5});
        auto tr = pr->add_notes("Part " + std::to_string(k), t, 0);
        for (auto e : {Project::Effect::equaliser, Project::Effect::compressor, Project::Effect::reverb, Project::Effect::delay}) pr->add_effect(tr.get(), e);
    }
    auto mic = pr->add_audio_track("Mic"), keys = pr->add_midi_track("Keys");
    for (auto* t : {mic.get(), keys.get()}) {
        pr->set_arm(*t, true);
        pr->add_effect(t, Project::Effect::reverb);
    }
    assert(pr->tracks().size() >= 12);
    pr->loop(0, 8);

    Recorder rec({.wav = dir.getChildFile("soak.wav"), .mid = dir.getChildFile("soak.mid"), .rate = kRate, .from = 0, .loop_from = 0, .loop_to = 8});
    ears.tape(&rec), ears.follow(pr.get());
    pr->play(0);
    wait(2000);
    const double before = rss_mb();
    const auto late0 = card.late.load();
    const auto lost0 = ears.lost_samples();
    card.worst = 0;
    const auto end = juce::Time::getMillisecondCounterHiRes() + minutes * 60000;
    while (juce::Time::getMillisecondCounterHiRes() < end) wait(500);
    const double after = rss_mb();
    const auto late = card.late.load() - late0;
    const auto lost = ears.lost_samples() - lost0;
    ears.tape(nullptr);
    assert(rec.trouble().isEmpty());
    pr->stop(), ears.follow(nullptr);

    const double recorded = double(dir.getChildFile("soak.wav").getSize()) / 1048576.0;
    std::printf("%.2f min, %llu blocks: worst block %.2f ms of %.2f; late %llu; lost samples %llu; memory %.0f -> %.0f MB, recording %.1f MB\n", minutes,
                (unsigned long long)card.blocks.load(), double(card.worst.load()), 1000.0 * kBlock / kRate, (unsigned long long)late, (unsigned long long)lost, before, after, recorded);
    const bool ok = late == 0 && lost == 0 && after - before <= recorded + 20;
    mic = nullptr, keys = nullptr;
    pr.reset();
    dir.deleteRecursively();
    std::puts(ok ? "soak: passed" : "soak: FAILED");
    return ok ? 0 : 1;
}
