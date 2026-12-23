// What stage D1 (docs/DESKTOP_PLAN.md) asks that speed_test and project_test do not: the microphone's pitch, and
// a recording whose speed changes while it plays. No window, no sound card: a thread plays the card.
#include "heard.hpp"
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

#ifndef __has_feature  // Clang's
#define __has_feature(x) 0
#endif
#if __has_feature(realtime_sanitizer)
#define REALTIME [[clang::nonblocking]]
static const bool kTimed = false;
#else
#define REALTIME
static const bool kTimed = !std::getenv("F0CRAFT_UNTIMED");
#endif

// How often the sound callback asks for memory or gives it back: never, by our rule. Tracktion does.
static thread_local bool in_callback = false;
static std::atomic<int> asked_for_memory{0};
extern "C" {
void* __real_malloc(std::size_t);
void* __real_calloc(std::size_t, std::size_t);
void* __real_realloc(void*, std::size_t);
void __real_free(void*);
void* __wrap_malloc(std::size_t n) { return asked_for_memory += in_callback, __real_malloc(n); }
void* __wrap_calloc(std::size_t n, std::size_t m) { return asked_for_memory += in_callback, __real_calloc(n, m); }
void* __wrap_realloc(void* p, std::size_t n) { return asked_for_memory += in_callback, __real_realloc(p, n); }
void __wrap_free(void* p) { asked_for_memory += in_callback && p, __real_free(p); }
}
void* operator new(std::size_t n) {
    if (void* p = __wrap_malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { __wrap_free(p); }
void operator delete(void* p, std::size_t) noexcept { __wrap_free(p); }
static void memory(const char* when) { std::printf("  callback and memory, %s: %d times\n", when, asked_for_memory.exchange(0)); }

static void period(te::HostedAudioDeviceInterface& io, juce::AudioBuffer<float>& b, juce::MidiBuffer& m) REALTIME { io.processBlock(b, m); }

struct Card {
    explicit Card(te::Engine& e) : io(e.getDeviceManager().getHostedAudioDeviceInterface()) {
        io.initialise({.sampleRate = kRate, .blockSize = kBlock, .useMidiDevices = false, .inputChannels = 2, .outputChannels = 2});
        io.prepareToPlay(kRate, kBlock);
        e.getDeviceManager().dispatchPendingUpdates();
        out.reserve(std::size_t(kRate) * 200), took.reserve(100'000);
        thread = std::thread([this] { run(); });
    }
    ~Card() { stop = true, thread.join(); }
    void run() {
        juce::AudioBuffer<float> b(2, kBlock);
        juce::MidiBuffer m;
        m.ensureSize(1024);
        auto next = std::chrono::steady_clock::now();
        while (!stop) {
            b.clear(), m.clear();
            const auto t0 = std::chrono::steady_clock::now();
            in_callback = true, period(io, b, m), in_callback = false;
            const auto t1 = std::chrono::steady_clock::now();
            took.push_back(std::chrono::duration<float, std::milli>(t1 - t0).count());
            out.insert(out.end(), b.getReadPointer(0), b.getReadPointer(0) + kBlock);
            now = out.size();
            std::this_thread::sleep_until(next += std::chrono::nanoseconds(std::int64_t(1e9 * kBlock / kRate)));
        }
    }
    te::HostedAudioDeviceInterface& io;
    std::vector<float> out, took;  // read by the test once the card has stopped or has passed that point
    float worst(std::size_t from) const { return *std::max_element(took.begin() + long(from / kBlock), took.begin() + long(now / kBlock)); }
    std::atomic<std::size_t> now{0};
    std::atomic<bool> stop{false};
    std::thread thread;
};

static void wait(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }
static double ms(std::size_t samples) { return double(samples) * 1000 / kRate; }

// A note into the microphone: the right pitch, and how long after it was played.
static void mic(juce::AudioBuffer<float>& b, Heard& h) REALTIME {
    const float* in[] = {b.getReadPointer(0)};
    float* out[] = {b.getWritePointer(1)};
    h.audioDeviceIOCallbackWithContext(in, 1, out, 1, b.getNumSamples(), {});
}
static void microphone() {
    Heard heard;
    heard.start(kRate, 0);
    juce::AudioBuffer<float> b(2, kBlock);
    int right = 0, wrong = 0;
    double oldest = 0;
    auto next = std::chrono::steady_clock::now();
    for (int i = 0; i < int(kRate) / 2; i += kBlock) {
        for (int k = 0; k < kBlock; ++k) b.setSample(0, k, 0.3f * float(std::sin(2 * juce::MathConstants<double>::pi * 440 * (i + k) / kRate)));
        mic(b, heard);
        heard.read([&](const Heard::Pitch& p) { std::abs(p.midi - 69) < 0.1 ? ++right : ++wrong, oldest = std::max(oldest, p.age_sec); });
        std::this_thread::sleep_until(next += std::chrono::nanoseconds(std::int64_t(1e9 * kBlock / kRate)));
    }
    std::printf("microphone to pitch: %d right, %d wrong, at most %.0f ms old\n", right, wrong, 1000 * oldest);
    CHECK(right > 20 && wrong <= 2 && (!kTimed || oldest < 0.06));
}

int main() {
    const juce::ScopedJuceInitialiser_GUI juce_;
    std::setvbuf(stdout, nullptr, _IOLBF, 4096);
    microphone();
    const auto folder = juce::File::createTempFile("f0craft-proof");
    folder.createDirectory();
    {
        te::Engine engine(std::make_unique<te::PropertyStorage>("f0craft-proof"), nullptr, std::make_unique<Behaviour>());
        Card card(engine);
        engine.getDeviceManager().rescanMidiDeviceList();
        std::unique_ptr<Project> pr;
        wait(300);  // the devices are found on a timer
        const auto since = [](auto t) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); };

        // --- a recording at another speed while it plays: a tone that rises 200 Hz a second, so that its
        // pitch says which place of the song is heard ---
        const auto wav = folder.getChildFile("tone.wav");
        {
            juce::AudioBuffer<float> b(2, 20 * int(kRate));
            for (int i = 0; i < b.getNumSamples(); ++i)
                for (int c = 0; c < 2; ++c) b.setSample(c, i, 0.25f * float(std::sin(2 * juce::MathConstants<double>::pi * (200 + 100 * i / kRate) * i / kRate)));
            std::unique_ptr<juce::OutputStream> o = wav.createOutputStream();
            juce::WavAudioFormat().createWriterFor(o, juce::AudioFormatWriterOptions{}.withSampleRate(kRate).withNumChannels(2).withBitsPerSample(24))->writeFromAudioSampleBuffer(b, 0, b.getNumSamples());
        }
        Song tone{{"t", "Tone", ""}, {}};
        tone.doc.metadata.duration_sec = 20;
        tone.doc.global_analysis.tempo = umds::Tempo{.bpm = 100};
        pr = Project::from_song(engine, tone);
        pr->add_recording(wav);
        wait(1000);
        pr->play(), wait(500), asked_for_memory = 0, wait(1000), memory("1 s of a recording");
        for (const double rate : {0.5, 1.25, 0.75, 1.0}) {
            const auto asked = card.now.load();
            const double before = pr->song_time();
            pr->set_speed(rate);
            double least = 1e9, most = -1e9;  // the line never jumps
            for (auto t0 = std::chrono::steady_clock::now(); since(t0) < 100; std::this_thread::sleep_for(std::chrono::milliseconds(1))) {
                const double off = pr->song_time() - before - since(t0) / 1000 * rate;
                least = std::min(least, off), most = std::max(most, off);
            }
            wait(700);
            const auto a = card.now.load();
            const double p = pr->song_time();
            wait(400);
            const double moved = (pr->song_time() - p) / (double(card.now - a) / kRate);
            // The longest silence after the change, and the pitch half a second later.
            std::size_t quiet = 0, longest = 0, last = asked;
            for (std::size_t i = asked; i < a; ++i) {
                quiet = std::abs(card.out[i]) < 0.02f ? quiet + 1 : 0;
                if (quiet > longest) longest = quiet, last = i;
            }
            const auto heard_at = [&](std::size_t from) {  // song seconds, from the crossings of 20 ms
                double first = 0, last_up = 0;
                int ups = -1;
                for (std::size_t i = from; i < from + 960; ++i)
                    if (card.out[i - 1] < 0 && card.out[i] >= 0) {
                        last_up = double(i) - card.out[i] / (card.out[i] - card.out[i - 1]);
                        if (++ups == 0) first = last_up;
                    }
                return (ups * kRate / (last_up - first) - 200) / 200;
            };
            // Until what is heard is where the line is, within 50 ms of the song. Back at 1.00 RubberBand lines its
            // phases up with the original, once, after 0.17 s: the pitch ripples for 20 ms.
            double heard_after = -1, off = 0;
            int astray = 0;
            for (std::size_t i = asked; i + 960 < a; i += 240) {
                off = heard_at(i) - (before + (double(i - asked) + 480) / kRate * rate);
                const bool there = std::abs(off) < 0.05;
                if (there && heard_after < 0) heard_after = ms(i - asked) + 10;
                astray += !there && heard_after >= 0;
            }
            std::printf("to %.2fx: runs at %.2f, line off by %.0f to %.0f ms, silent for %.0f ms (until %.0f ms after), heard after %.0f ms, then %.0f ms from the line; slowest block %.2f ms\n", rate, moved, 1000 * least, 1000 * most, ms(longest), ms(last - asked), heard_after, 1000 * off, card.worst(asked));
            CHECK(!kTimed || card.worst(asked) < 1000 * kBlock / kRate);
            CHECK(std::abs(moved - rate) < 0.03);
            CHECK(!kTimed || (least > -0.03 && most < 0.03));
            CHECK(!kTimed || (heard_after >= 0 && heard_after < 100 && astray <= 6));
            CHECK(std::abs(off) < 0.05);
            CHECK(!kTimed || ms(longest) < 20);
        }
        memory("four changes of speed, 5 s");
        pr->stop(), wait(200);
        pr->go_to(10), pr->set_speed(0.5), wait(50);
        CHECK(std::abs(pr->song_time() - 10) < 0.01);  // also while nothing plays the place in the song stays
    }
    folder.deleteRecursively();
    std::puts(failures ? "FAILED" : "ok");
    return failures != 0;
}
