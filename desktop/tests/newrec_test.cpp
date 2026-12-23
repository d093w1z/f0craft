// A New recording: a phrase played in is kept in a project of its own, saved at once in the projects folder,
// the sound on its audio track and its notes on the MIDI track within 50 ms, each with its confidence,
// source, algorithm, cents and pitch curve. Nothing here reaches the library or its server. Then the user's
// own recordings, fed in as takes, are written down and scored against what was played.
#include "portable.hpp"
#include "recorder.hpp"
#include "scoring/scorer.hpp"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <thread>

using namespace f0craft;
using namespace f0craft::desk;

// As Ears hands it over, in periods on the sample clock, many times faster than a sound card.
static void feed(Recorder& r, const float* x, std::size_t n) {
    constexpr std::size_t kBlock = 256;
    for (std::size_t i = 0; i < n; i += kBlock) {
        r.period(1000 + i, x + i, int(std::min(kBlock, n - i)), true, std::int64_t(i));
        if (i / kBlock % 8 == 7) std::this_thread::sleep_for(std::chrono::milliseconds(5));  // some 8 times a sound card
    }
}

struct Written { juce::File folder; umds::Track notes; int sound = 0, hearing = 0; };

static Written record(te::Engine& e, const juce::File& data, const float* x, std::size_t n, double rate, double bpm) {
    Written w;
    {
        auto p = recording_project(e, bpm, data);
        w.folder = p->folder();
        assert(w.folder.isDirectory() && w.folder.getParentDirectory() == data.getChildFile("projects"));
        const auto audio = w.folder.getChildFile("audio");
        Recorder r({.wav = audio.getChildFile("Recording.wav"), .mid = audio.getChildFile("Recording.mid"), .rate = rate, .notes = true});
        feed(r, x, n);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));  // the writer has cut what came
        assert(r.show(*p));
        for (auto* t : p->tracks())
            for (auto* c : t->getClips())
                if (auto* m = dynamic_cast<te::MidiClip*>(c); m && c->getName() == "Hearing") w.hearing += m->getSequence().getNotes().size();
        if (r.trouble().isNotEmpty()) std::printf("%s %.0f %d\n", r.trouble().toRawUTF8(), rate, int(n));
        assert(r.trouble().isEmpty());
        assert(keep_recording_project(*p, r));
    }
    auto p = Project::open(e, w.folder);
    assert(p);
    for (auto* t : p->tracks())
        for (auto* c : t->getClips()) {
            assert(c->getName() != "Hearing");
            if (auto* a = dynamic_cast<te::AudioClipBase*>(c)) {
                assert(a->getOriginalFile().existsAsFile() && a->getOriginalFile().isAChildOf(w.folder));
                ++w.sound;
            } else if (auto* m = dynamic_cast<te::MidiClip*>(c)) {
                const double b0 = p->edit->tempoSequence.toBeats(c->getPosition().getStart()).inBeats();
                if (const auto a = m->state[juce::Identifier("f0_algorithm")].toString(); a.isNotEmpty()) w.notes.algorithm = a.toStdString();
                for (auto* note : m->getSequence().getNotes()) w.notes.notes.push_back(note_of(*note, b0, p->bpm));
            }
        }
    return w;
}

int main() {
    const juce::ScopedJuceInitialiser_GUI juce_;
    std::setvbuf(stdout, nullptr, _IOLBF, 4096);
    const auto dir = juce::File::createTempFile("f0craft-newrec");
    dir.createDirectory();
    const auto home = dir.getFullPathName().toStdString();
    // No server: the port answers nothing, and nothing of the user's is read or written.
    setenv("HOME", home.c_str(), 1), setenv("F0CRAFT_DATA", (home + "/data").c_str(), 1), setenv("F0CRAFT_API_PORT", "9", 1);
    te::Engine engine(std::make_unique<te::PropertyStorage>("f0craft-newrec-test"), nullptr, std::make_unique<Behaviour>());
    const auto data = dir.getChildFile("data");

    {   // A synthetic phrase.
        const double rate = 48000;
        struct Played { int pitch; double cents, from, to; };
        const std::vector<Played> phrase{{60, 0, 0.30, 0.80}, {64, 20, 1.00, 1.40}, {67, -15, 1.60, 2.30}, {72, 0, 2.50, 3.00}};
        std::vector<float> x(std::size_t(3.4 * rate));
        double phase = 0;
        for (const auto& p : phrase) {
            const double hz = 440 * std::pow(2.0, (p.pitch + p.cents / 100 - 69) / 12);
            for (auto i = std::size_t(p.from * rate); i < std::size_t(p.to * rate); ++i) {
                const double t = double(i) / rate - p.from, env = std::min({1.0, t / 0.01, (p.to - p.from - t) / 0.02});
                phase += 2 * M_PI * hz / rate;
                x[i] = float(0.3 * env * (std::sin(phase) + 0.5 * std::sin(2 * phase) + 0.25 * std::sin(3 * phase)));
            }
        }
        const auto w = record(engine, data, x.data(), x.size(), rate, 120);
        std::printf("  %d notes shown while recording; %d sound clip, %d notes kept\n", w.hearing, w.sound, int(w.notes.notes.size()));
        assert(w.hearing >= 3 && w.sound == 1);
        assert(data.getChildFile("projects").getNumberOfChildFiles(juce::File::findDirectories) == 1);
        assert(w.notes.algorithm && !w.notes.algorithm->empty());
        assert(w.notes.notes.size() == phrase.size());
        for (std::size_t i = 0; i < phrase.size(); ++i) {
            const auto& n = w.notes.notes[i];
            const double end = n.start_sec + n.duration_sec;
            std::printf("  %d %+.0f %.3f %.3f %.2f %s\n", n.pitch_midi, n.cents_offset, n.start_sec, end, n.confidence, n.source.c_str());
            assert(n.pitch_midi == phrase[i].pitch);
            assert(std::abs(n.start_sec - phrase[i].from) < 0.05 && std::abs(end - phrase[i].to) < 0.05);
            assert(std::abs(n.cents_offset - phrase[i].cents) < 10);
            assert(n.confidence > 0 && n.confidence <= 1 && !n.source.empty() && n.source != "human_edit");
            assert(n.pitch_contour && !n.pitch_contour->empty());
        }
    }

    // The user's recordings: each is written down and scored as the instrument check scores it.
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    int tunes = 0;
    bool all = true;
    for (const auto& f : juce::File(TUNES).findChildFiles(juce::File::findFiles, false, "*.json")) {
        std::ifstream in(f.getFullPathName().toStdString());
        const auto take = nlohmann::json::parse(in);
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(f.withFileExtension("wav")));
        if (!reader) continue;
        juce::AudioBuffer<float> b(int(reader->numChannels), int(reader->lengthInSamples));
        reader->read(&b, 0, b.getNumSamples(), 0, true, true);
        std::vector<float> x(std::size_t(b.getNumSamples()));
        for (int c = 0; c < b.getNumChannels(); ++c)
            for (int i = 0; i < b.getNumSamples(); ++i) x[std::size_t(i)] += b.getSample(c, i) / float(b.getNumChannels());
        const auto w = record(engine, data, x.data(), x.size(), reader->sampleRate, take.value("bpm", 120.0));
        umds::Track ref{.track_id = "tune", .role = "melody", .instrument = take.value("instrument", ""), .provenance = "human_verified"};
        int i = 0;
        for (const auto& cue : take["cues"]) {
            umds::Note n;
            n.note_id = "n_" + std::to_string(++i), n.pitch_midi = cue[0].get<int>(), n.start_sec = cue[1].get<double>();
            n.duration_sec = cue[2].get<double>() - n.start_sec, n.cents_offset = 0, n.confidence = 1, n.source = "written";
            ref.notes.push_back(n);
        }
        auto played = w.notes;
        played.track_id = "take", played.role = "melody", played.instrument = ref.instrument, played.provenance = "auto_transcribed";
        const auto s = scoring::score(ref, played, {.mode = "dtw_practice", .instrument = "audio"})["summary"];
        const double score = s["composite_score"].get<double>();
        const bool clean = take.value("style", "") == "tune";
        std::printf("  %-18s score %.0f: %d of %d notes, %d extra, timing %.0f%%, intonation %.0f%%%s\n", f.getFileNameWithoutExtension().toRawUTF8(), score,
                    s["matched"].get<int>(), s["reference_notes"].get<int>(), s["extra"].get<int>(), 100 * s["timing_score"].get<double>(),
                    100 * s["intonation"]["score"].get<double>(), clean ? "" : " (held notes, not judged)");
        // P19: at least 90% of the tune's notes written, and no more than a fifth extra. The score above also
        // judges the player's timing, which a correct transcription can't make better.
        const double found = double(s["matched"].get<int>()) / s["reference_notes"].get<int>(), extra = double(s["extra"].get<int>()) / s["reference_notes"].get<int>();
        if (clean) ++tunes, all = all && found >= .9 && extra <= .2;
    }
    std::printf("  %d clean tunes\n", tunes);
    dir.deleteRecursively();
    assert(all);
    std::puts("newrec: passed");
}
