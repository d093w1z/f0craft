// A clip taken apart by a pretend server: the parts and the notes land where the clip's stretch starts, at the
// same beat whatever the tempo, as one undo step; notes keep what made them; a cancel leaves nothing.
#include "separate.hpp"

#include <cassert>
#include <cmath>

using namespace f0craft;
using namespace f0craft::desk;
using nlohmann::json;

static bool ms(double a, double b) { return std::abs(a - b) < 5e-4; }

// A mono WAV whose every sample says how far into it it is, 0 to 1.
static void ramp(const juce::File& f, double sec) {
    f.deleteFile();
    std::unique_ptr<juce::OutputStream> os = f.createOutputStream();
    auto w = juce::WavAudioFormat().createWriterFor(os, juce::AudioFormatWriterOptions{}.withSampleRate(44100).withNumChannels(1).withBitsPerSample(16));
    juce::AudioBuffer<float> b(1, int(sec * 44100));
    for (int i = 0; i < b.getNumSamples(); ++i) b.setSample(0, i, float(i) / float(b.getNumSamples()));
    assert(w && w->writeFromAudioSampleBuffer(b, 0, b.getNumSamples()));
}

struct Pretend {
    struct Job { std::string state = "queued"; double progress = 0; double sec = 0, first = 0; };
    std::map<std::string, Job> jobs;
    std::vector<std::string> cancels;
    juce::MemoryBlock stem;  // what every stem sounds like
    Server server() {
        return {[this](const juce::File& wav, Api::Done done) {
                    juce::AudioFormatManager m;
                    m.registerBasicFormats();
                    std::unique_ptr<juce::AudioFormatReader> r(m.createReaderFor(wav));
                    assert(r);
                    juce::AudioBuffer<float> b(1, 1);
                    r->read(&b, 0, 1, 0, true, false);
                    const auto id = "job" + std::to_string(jobs.size() + 1);
                    jobs[id] = {"queued", 0, double(r->lengthInSamples) / r->sampleRate, b.getSample(0, 0)};
                    done({202, {{"job_id", id}, {"state", "queued"}}});
                },
                [this](const std::string& method, const std::string& path, Api::Done done) {
                    Api::Answer a{200};
                    const auto parts = juce::StringArray::fromTokens(juce::String(path), "/", "");
                    const auto id = parts[2].toStdString();
                    assert(jobs.count(id));
                    auto& j = jobs[id];
                    if (method == "POST") cancels.push_back(id), j.state = "cancelled";
                    else if (parts.size() == 3) a.body = {{"job_id", id}, {"state", j.state}, {"progress", j.progress}};
                    else if (parts[3] == "tracks") {
                        json notes = json::array();
                        notes.push_back({{"note_id", "n_00001"}, {"pitch_midi", 64}, {"cents_offset", -8.0}, {"start_sec", 0.5}, {"duration_sec", 0.25}, {"velocity", 80},
                                         {"confidence", 0.42}, {"source", "basic_pitch_icassp_2022"},
                                         {"pitch_contour", {{{"t_offset_sec", 0}, {"cents", -10}, {"freq_hz", 329}}, {{"t_offset_sec", .1}, {"cents", -6}, {"freq_hz", 330}}}}});
                        a.body = {{"tracks", {{{"track_id", "demucs_vocals_basic_pitch"}, {"role", "melody"}, {"instrument", "vocals"}, {"provenance", "algorithmic"},
                                               {"algorithm", "htdemucs+basic_pitch"}, {"notes", notes}},
                                              {{"track_id", "demucs_bass_basic_pitch"}, {"role", "melody"}, {"instrument", "bass"}, {"provenance", "algorithmic"},
                                               {"algorithm", "htdemucs+basic_pitch"}, {"notes", json::array()}}}},
                                  {"stems", {"vocals", "drums"}}};
                    } else a.bytes.assign(static_cast<const char*>(stem.getData()), stem.getSize());
                    if (done) done(a);
                }};
    }
};

int main() {
    const juce::ScopedJuceInitialiser_GUI juce_;
    te::Engine engine(std::make_unique<te::PropertyStorage>("f0craft-separate-test"), nullptr, std::make_unique<Behaviour>());
    auto pr = Project::empty(engine, 120);
    auto& p = *pr;
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("f0craft-separate-test");
    dir.createDirectory();
    const auto song = dir.getChildFile("song.wav"), part = dir.getChildFile("part.wav");
    ramp(song, 4), ramp(part, 1);
    Pretend server;
    assert(part.loadFileAsData(server.stem));

    // Four seconds of sound at 2 s.
    auto* clip = p.add_files({song}, 2).tracks[0]->getClips()[0];
    const auto count = [&] { return p.tracks().size(); };
    const auto nth = [&](int i) { auto v = p.tracks(); v.removeFirstMatchingValue(p.keys.get()); return v[i]; };  // the keys' track stays last
    const auto last = [&] { return nth(count() - (p.keys ? 2 : 1)); };
    const int before = count();

    Separating s(p, server.server());
    juce::StringArray said;
    s.on_message = [&](const juce::String& m) { said.add(m); };

    // Into parts, all of it: the stretch sent is the clip's four seconds; progress shows while it runs.
    assert(s.add(*clip, Separating::parts, 0, 1e9).isEmpty());
    assert(s.jobs().size() == 1 && s.of(*clip) && server.jobs.size() == 1);
    assert(ms(server.jobs["job1"].sec, 4) && std::abs(server.jobs["job1"].first) < 1e-3);
    server.jobs["job1"] = {"running", .4};
    s.poll();
    assert(s.jobs()[0].state == "running" && ms(s.jobs()[0].progress, .4));
    server.jobs["job1"].state = "done";
    s.poll();
    assert(s.jobs().empty() && count() == before + 2);
    for (int i = before; i < count(); ++i) {
        auto* t = nth(i - (p.keys ? 1 : 0));
        assert(t->getClips().size() == 1 && ms(t->getClips()[0]->getPosition().getStart().inSeconds(), 2));
        assert(dynamic_cast<te::WaveAudioClip*>(t->getClips()[0]) && t->getClips()[0]->getPosition().getLength().inSeconds() > .99);
    }
    assert(last()->getName() == "Drums" && nth(count() - (p.keys ? 3 : 2))->getName() == "Vocals");
    assert(p.undo_steps()[0] == "Separate into parts");
    p.undo();
    assert(count() == before);

    // Into MIDI, a stretch of it: 3 to 4.5 s, one second into the sound.
    assert(s.add(*clip, Separating::midi, 3, 4.5).isEmpty());
    assert(ms(server.jobs["job2"].sec, 1.5) && std::abs(server.jobs["job2"].first - .25) < 1e-3);
    server.jobs["job2"].state = "done";
    s.poll();
    assert(count() == before + 1 && p.undo_steps()[0] == "Turn into MIDI");  // the bass had no notes
    {
        auto* mc = dynamic_cast<te::MidiClip*>(last()->getClips()[0]);
        assert(mc && ms(mc->getPosition().getStart().inSeconds(), 3) && last()->getName() == "Vocals");
        auto* n = mc->getSequence().getNotes()[0];
        assert(ms(n->getStartBeat().inBeats(), 1) && ms(n->getLengthBeats().inBeats(), .5));
        const auto x = note_of(*n, mc->getStartBeat().inBeats(), 120);
        assert(ms(x.start_sec, 3.5) && x.confidence == .42 && x.source == "basic_pitch_icassp_2022" && x.cents_offset == -8 && x.velocity == 80);
        assert(x.pitch_contour && x.pitch_contour->size() == 2 && ms(x.pitch_contour->at(1).cents, -6));
        assert(mc->state["f0_algorithm"].toString() == "htdemucs+basic_pitch");
    }
    p.undo();
    assert(count() == before);

    // At another tempo, and the tempo changed while it ran: at the beat where it started.
    p.set_bpm(90);
    assert(s.add(*clip, Separating::midi, 0, 1e9).isEmpty());  // the clip is on beat 4
    p.set_bpm(60);                                              // beat 4 is now at 4 s
    server.jobs["job3"].state = "done";
    s.poll();
    {
        auto* mc = dynamic_cast<te::MidiClip*>(last()->getClips()[0]);
        assert(mc && ms(mc->getPosition().getStart().inSeconds(), 4) && ms(mc->getStartBeat().inBeats(), 4));
        assert(ms(clip->getPosition().getStart().inSeconds(), 4));  // Tracktion keeps the clip on its beat too
        assert(ms(mc->getSequence().getNotes()[0]->getStartBeat().inBeats(), .5));
    }
    p.undo();
    assert(count() == before);

    // Several at once, then cancelled: the server is told, nothing lands, no file stays.
    assert(s.add(*clip, Separating::parts, 0, 1e9).isEmpty() && s.add(*clip, Separating::midi, 4, 5).isEmpty());
    assert(s.jobs().size() == 2);
    const auto folders = std::pair(s.jobs()[0].folder, s.jobs()[1].folder);
    assert(folders.first.isDirectory() && folders.second.isDirectory());
    server.jobs["job4"].state = "running";
    s.poll();
    s.cancel(s.jobs()[0].key);
    s.cancel(s.jobs()[0].key);
    assert(s.jobs().empty() && server.cancels == std::vector<std::string>({"job4", "job5"}));
    s.poll();
    assert(count() == before && !folders.first.exists() && !folders.second.exists());

    // Not a clip of sound.
    p.add_midi_track("Keys");
    assert(s.add(*p.parts.back().clip, Separating::midi, 0, 1e9).isNotEmpty());
    assert(said.size() == 3);

    dir.deleteRecursively();
    return 0;
}
