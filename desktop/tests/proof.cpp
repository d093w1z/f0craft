// The questions of stage D1 (docs/DESKTOP_PLAN.md) that need no window and no sound card: a thread plays
// the card, a block every 2.7 ms, and what comes out is measured.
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
        out.reserve(std::size_t(kRate) * 200), took.reserve(100'000), done.reserve(100'000);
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
            if (const int k = key.exchange(-1); k >= 0) {
                m.addEvent(juce::MidiMessage::noteOn(1, k, juce::uint8(110)), 0);
                key_at = out.size();
            }
            const auto t0 = std::chrono::steady_clock::now();
            in_callback = true, period(io, b, m), in_callback = false;
            const auto t1 = std::chrono::steady_clock::now();
            took.push_back(std::chrono::duration<float, std::milli>(t1 - t0).count()), done.push_back(t1);
            out.insert(out.end(), b.getReadPointer(0), b.getReadPointer(0) + kBlock);
            now = out.size();
            std::this_thread::sleep_until(next += std::chrono::nanoseconds(std::int64_t(1e9 * kBlock / kRate)));
        }
    }
    te::HostedAudioDeviceInterface& io;
    std::vector<float> out, took;  // read by the test once the card has stopped or has passed that point
    std::vector<std::chrono::steady_clock::time_point> done;  // when each block was ready
    float worst(std::size_t from) const { return *std::max_element(took.begin() + long(from / kBlock), took.begin() + long(now / kBlock)); }
    std::atomic<std::size_t> now{0}, key_at{0};
    std::atomic<int> key{-1};
    std::atomic<bool> stop{false};
    std::thread thread;
};

static void wait(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }
static double ms(std::size_t samples) { return double(samples) * 1000 / kRate; }

static umds::Track part(const char* id, int notes, double every) {
    umds::Track t{.track_id = id, .role = "melody", .instrument = "x", .provenance = "algorithmic", .algorithm = "basic_pitch"};
    for (int i = 0; i < notes; ++i)
        t.notes.push_back({.note_id = id + std::to_string(i), .pitch_midi = 48 + i % 30, .cents_offset = -12.5, .start_sec = i * every, .duration_sec = every * .9,
                           .velocity = 80, .confidence = 0.25 + (i % 3) * 0.25, .source = "basic_pitch_icassp_2022",
                           .pitch_contour = std::vector<umds::ContourPoint>{{0, 440, 1.5}, {0.01, 441, -2}}});
    return t;
}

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
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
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

        // --- a song of 10,000 notes ---
        Song song{{"s", "Big", ""}, {}};
        song.doc.metadata.duration_sec = 200;
        song.doc.global_analysis.tempo = umds::Tempo{.bpm = 100};
        for (int p = 0; p < 10; ++p) song.doc.tracks.push_back(part(("part" + std::to_string(p) + "_").c_str(), 1000, 0.2));
        auto t = std::chrono::steady_clock::now();
        pr = Project::from_song(engine, song);
        const double opened = since(t);
        std::printf("open 10,000 notes: %.0f ms\n", opened);

        // --- what our notes say survives copy, split, undo and saving ---
        {
            const auto same = [](const umds::Note& a, const umds::Note& b) {
                return a.pitch_midi == b.pitch_midi && a.cents_offset == b.cents_offset && a.confidence == b.confidence && a.source == b.source && a.velocity == b.velocity &&
                       a.pitch_contour && b.pitch_contour && a.pitch_contour->size() == b.pitch_contour->size() && a.pitch_contour->back().cents == b.pitch_contour->back().cents && std::abs(a.start_sec - b.start_sec) < 1e-6 && std::abs(a.duration_sec - b.duration_sec) < 1e-6;
            };
            auto& clip = *pr->parts[0].clip;
            const auto& first = song.doc.tracks[0].notes;
            const auto all = [&](te::MidiClip& c, double from_beat, std::size_t from, std::size_t count) {
                const auto notes = c.getSequence().getNotes();
                if (std::size_t(notes.size()) < count) return false;
                for (std::size_t i = 0; i < count; ++i)
                    if (!same(first[from + i], note_of(*notes[int(i)], from_beat, pr->bpm))) return false;
                return true;
            };
            CHECK(all(clip, 0, 0, 1000));
            auto& um = pr->edit->getUndoManager();
            um.beginNewTransaction();
            auto* copy = clip.getSequence().addNote(*clip.getSequence().getNote(5), &um);
            CHECK(copy && same(first[5], note_of(*copy, 0, pr->bpm)));
            um.beginNewTransaction();
            clip.getSequence().getNote(5)->setNoteNumber(99, &um);
            um.undo(), um.undo();
            CHECK(clip.getSequence().getNumNotes() == 1000 && all(clip, 0, 0, 1000));
            {  // 1,000 notes pasted at once, and taken back
                std::vector<juce::ValueTree> copies;
                for (auto* n : clip.getSequence().getNotes()) copies.push_back(n->state.createCopy());
                um.beginNewTransaction();
                const auto t0 = std::chrono::steady_clock::now();
                for (auto& n : copies) n.setProperty(te::IDs::b, double(n[te::IDs::b]) + 4, nullptr), clip.getSequence().state.addChild(n, -1, &um);
                CHECK(clip.getSequence().getNotes().size() == 2000);
                const double paste = since(t0);
                const auto t1 = std::chrono::steady_clock::now();
                um.undo();
                CHECK(clip.getSequence().getNotes().size() == 1000);
                std::printf("1,000 notes: pasted in %.0f ms, undone in %.0f ms\n", paste, since(t1));
                CHECK(!kTimed || (paste < 50 && since(t1) < 50));
            }
            um.beginNewTransaction();
            auto second = te::Clip::Ptr(pr->parts[0].track->splitClip(clip, te::TimePosition::fromSeconds(100)));
            auto* right = dynamic_cast<te::MidiClip*>(second.get());
            CHECK(right && all(*right, right->getContentStartBeat().inBeats(), 0, 1000));  // Tracktion keeps all notes in both and shows a part
            um.undo();
            CHECK(pr->parts[0].track->getClips().size() == 1 && all(clip, 0, 0, 1000));
            const auto file = folder.getChildFile("song.xml");
            pr->edit->flushState();
            CHECK(file.replaceWithText(pr->edit->state.toXmlString()));
            auto again = te::Edit::createEdit({.engine = engine, .editState = juce::ValueTree::fromXml(file.loadFileAsString()), .editProjectItemID = {}});
            auto* c = dynamic_cast<te::MidiClip*>(te::findClipForID(*again, clip.itemID));
            CHECK(c && all(*c, 0, 0, 1000) && c->state["f0_algorithm"].toString() == "basic_pitch");
            std::printf("notes' details: %s\n", failures ? "LOST" : "kept by copy, split, undo and saving");
        }

        // --- a key, while nothing plays ---
        memory("opening and editing"), wait(500), memory("0.5 s of nothing");
        const auto sounds = [&](std::size_t from, float over = 1e-4f) {
            for (std::size_t i = from; i < card.now; ++i)
                if (std::abs(card.out[i]) > over) return i;
            return std::size_t(0);
        };
        for (int k = 0; k < 3; ++k) {
            card.key = 60 + k;
            wait(60);
            const auto at = sounds(card.key_at);
            CHECK(at && ms(at - card.key_at) < 5);
            if (!k) std::printf("key to sound, without the sound card: %.1f ms\n", at ? ms(at - card.key_at) : -1.0);
        }
        memory("three keys");
        pr.reset(), pr = Project::from_song(engine, song);  // lets go of the keys
        wait(300), asked_for_memory = 0;

        // --- Play, 10,000 notes ---
        for (auto& p : pr->parts) p.track->setMute(false);
        std::vector<double> starts;
        float held = 0;  // the longest a block was kept waiting by Play
        for (int k = 0; k < 5; ++k) {
            pr->go_to(10 * k), wait(200);
            const auto from = card.now.load();
            const auto asked = std::chrono::steady_clock::now();
            pr->play();
            wait(250);
            const auto at = sounds(from);
            starts.push_back(at ? std::chrono::duration<double, std::milli>(card.done[at / kBlock] - asked).count() : 1e9);
            held = std::max(held, card.worst(from));
            pr->stop(), wait(600);
        }
        std::printf("Play to sound, 10 parts:");
        for (double s : starts) std::printf(" %.0f", s);
        std::printf(" ms; the slowest block meanwhile %.2f ms\n", held);
        CHECK(!kTimed || held < 1000 * kBlock / kRate);
        CHECK(!kTimed || *std::max_element(starts.begin(), starts.end()) < 50);
        {
            memory("Play five times");
            pr->go_to(0), pr->play(), wait(200), asked_for_memory = 0;
            const auto from = card.took.size();
            wait(3000), memory("3 s of 10 parts");
            auto x = std::vector<float>(card.took.begin() + long(from), card.took.begin() + long(from) + 1000);
            std::sort(x.begin(), x.end());
            std::printf("one block of %.2f ms: median %.2f, 99 of 100 under %.2f, worst %.2f ms\n", 1000 * kBlock / kRate, x[500], x[990], x[999]);
            CHECK(!kTimed || x[990] < 1000 * kBlock / kRate * 0.7);
            pr->stop();
        }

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
        pr.reset(), pr = Project::from_song(engine, tone);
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
