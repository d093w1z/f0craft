// Recording in time: what is played goes back into the input a known delay later, and a key is pressed on
// a beat. The click recorded and the note land on their beats; a loop played three times gives three takes.
#include "ears.hpp"
#include "recorder.hpp"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <thread>

using namespace f0craft;
using namespace f0craft::desk;

constexpr double kRate = 48000;
constexpr int kBlock = 64, kDelay = 300;  // the round trip, in samples

struct Card {
    explicit Card(te::Engine& e) : io(e.getDeviceManager().getHostedAudioDeviceInterface()) {
        io.initialise({.sampleRate = kRate, .blockSize = kBlock, .useMidiDevices = false, .inputChannels = 2, .outputChannels = 2});
        io.prepareToPlay(kRate, kBlock);
        e.getDeviceManager().dispatchPendingUpdates();
    }
    void start(Ears& e) { ears = &e, played.reserve(std::size_t(kRate) * 120), thread = std::thread([this] { run(); }); }
    ~Card() { stop = true, thread.join(); }
    void run() {
        juce::AudioBuffer<float> b(2, kBlock);
        juce::MidiBuffer m;
        auto next = std::chrono::steady_clock::now();
        while (!stop) {
            const auto s = std::int64_t(played.size());
            for (int i = 0; i < kBlock; ++i) {
                const auto j = s + i - kDelay;
                const float x = j >= 0 ? played[std::size_t(j)] : 0.0f;
                b.setSample(0, i, x), b.setSample(1, i, x);
            }
            // A key goes down at the first period on or after its time: Ears dates it to that period's start.
            if (const double t = ears->song_time(std::uint64_t(s)); ears->rolling() && t >= 0) {
                if (const double on = key_on; on >= 0 && t >= on) ears->handleIncomingMidiMessage(nullptr, juce::MidiMessage::noteOn(1, 60, std::uint8_t(100))), key_on = -1, key_off = on + 0.2;
                if (const double off = key_off; off >= 0 && t >= off) ears->handleIncomingMidiMessage(nullptr, juce::MidiMessage::noteOff(1, 60)), key_off = -1;
            }
            io.processBlock(b, m);
            for (int i = 0; i < kBlock && played.size() < played.capacity(); ++i) played.push_back(0.5f * (b.getSample(0, i) + b.getSample(1, i)));
            std::this_thread::sleep_until(next += std::chrono::nanoseconds(std::int64_t(0.5e9 * kBlock / kRate)));  // twice as fast as a sound card
        }
    }
    te::HostedAudioDeviceInterface& io;
    Ears* ears = nullptr;
    std::vector<float> played;  // sample i was played at master sample i
    std::atomic<double> key_on{-1}, key_off{-1};
    std::atomic<bool> stop{false};
    std::thread thread;
};

static void wait(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }
template <class F> static void until(F done, const char* what) {
    for (int i = 0; !done(); ++i) {
        if (i == 10000) std::printf("waited 20 s for %s\n", what);
        assert(i < 10000);
        wait(2);
    }
}

static std::vector<te::Clip*> takes(te::AudioTrack& t) {
    std::vector<te::Clip*> out;
    for (auto* c : t.getClips()) if (c->getName().startsWith("Take ")) out.push_back(c);
    return out;
}
static double off_beat_ms(double t) { return 1000 * std::abs(t - 0.5 * std::round(t / 0.5)); }  // 120 bpm

int main() {
    const juce::ScopedJuceInitialiser_GUI juce_;
    std::setvbuf(stdout, nullptr, _IOLBF, 4096);
    te::Engine engine(std::make_unique<te::PropertyStorage>("f0craft-record-test"), nullptr, std::make_unique<Behaviour>());
    Card card(engine);
    Ears ears(engine);
    card.start(ears);
    until([&] { return ears.clock() >= 4 * kBlock; }, "the callback");
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("f0craft-record-test");
    dir.deleteRecursively();

    const auto session = [&](double from, double loop_to, double play_from, const char* name, auto&& done) {
        auto pr = Project::empty(engine, 120);
        auto mic = pr->add_audio_track("Mic"), keys = pr->add_midi_track("Keys");
        pr->set_arm(*mic, true), pr->set_arm(*keys, true);
        pr->edit->clickTrackEnabled = true;
        if (loop_to > 0) pr->loop(from, loop_to);
        Recorder rec({.wav = dir.getChildFile(juce::String(name) + ".wav"), .mid = dir.getChildFile(juce::String(name) + ".mid"), .rate = kRate, .round_trip = kDelay,
                      .from = from, .loop_from = loop_to > 0 ? from : 0, .loop_to = loop_to});
        ears.tape(&rec), ears.follow(pr.get());
        pr->play(play_from);
        until([&] { return ears.rolling() && ears.song_time(ears.clock()) >= 0; }, "the transport");
        done();
        ears.tape(nullptr);
        assert(rec.trouble().isEmpty());
        rec.keep(*pr);
        pr->stop(), ears.follow(nullptr);
        return std::tuple{std::move(pr), mic.get(), keys.get()};  // the edit goes after its tracks' last holder
    };

    {   // From a beat on, the clicks played come back into the input; a key goes down on a beat.
        card.key_on = 2.0;
        auto [pr, mic, keys] = session(1.0, 0, 0.0, "straight", [&] { until([&] { return ears.song_time(ears.clock()) >= 3.2; }, "three seconds"); });
        const auto sound = takes(*mic);
        assert(sound.size() == 1);
        auto* clip = sound[0];
        assert(std::abs(clip->getPosition().getStart().inSeconds() - 1.0) < 1e-6);
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(dir.getChildFile("straight.wav")));
        assert(reader);
        juce::AudioBuffer<float> b(1, int(reader->lengthInSamples));
        reader->read(&b, 0, b.getNumSamples(), 0, true, false);
        const auto offset = std::int64_t(std::llround(clip->getPosition().getOffset().inSeconds() * kRate));
        const double start = clip->getPosition().getStart().inSeconds();
        int clicks = 0;
        double worst = 0;
        for (std::int64_t i = offset, quiet = 4800; i < b.getNumSamples(); ++i) {
            if (std::abs(b.getSample(0, int(i))) < 0.02f) { ++quiet; continue; }
            if (quiet > 4800) {
                const double t = start + double(i - offset) / kRate;
                worst = std::max(worst, off_beat_ms(t)), ++clicks;
            }
            quiet = 0;
        }
        std::printf("  %d clicks recorded back, at most %.2f ms from their beats\n", clicks, worst);
        assert(clicks >= 3 && worst < 2);

        const auto played = takes(*keys);
        assert(played.size() == 1);
        auto* part = dynamic_cast<te::MidiClip*>(played[0]);
        assert(part && part->getSequence().getNotes().size() == 1);
        const double at = part->getSequence().getNotes()[0]->getEditStartTime(*part).inSeconds();
        std::printf("  the key recorded at %.4f s, %.2f ms from its beat\n", at, 1000 * std::abs(at - 2.0));
        assert(std::abs(at - 2.0) < 0.002);
    }

    {   // A loop from 1 s to 2 s, three times round and a little into the fourth.
        auto [pr, mic, keys] = session(1.0, 2.0, 0.5, "loop", [&] {
            int wraps = 0;
            double last = 0;
            until([&] {
                const double t = ears.song_time(ears.clock());
                if (t < last - 0.5) ++wraps;
                last = t;
                return wraps >= 3 && t >= 1.1;
            }, "three passes");
        });
        for (auto* t : {mic, keys}) {
            const auto all = takes(*t);
            std::printf("  %s: %d takes\n", t->getName().toRawUTF8(), int(all.size()));
            assert(all.size() == 3);
            for (std::size_t i = 0; i < all.size(); ++i) {
                const auto r = all[i]->getPosition().time;
                assert(std::abs(r.getStart().inSeconds() - 1.0) < 1e-6 && std::abs(r.getEnd().inSeconds() - 2.0) < 1e-6);
                assert(all[i]->isMuted() == (i + 1 < all.size()));  // the last one is heard
            }
        }
    }
    dir.deleteRecursively();
    std::puts("record: passed");
}
