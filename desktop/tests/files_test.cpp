// Projects as files: a saved song says all it said, a killed editor loses a few seconds at most, and a
// name never leads out of the projects folder.
#include "project.hpp"

#include <nlohmann/json.hpp>

#include <cassert>
#include <cmath>
#include <csignal>
#include <cstring>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace f0craft;
using namespace f0craft::desk;

static bool same(const umds::Note& a, const umds::Note& b) {
    const auto curve = [](const auto& c) { return c ? nlohmann::json(*c).dump() : std::string(); };
    const auto meta = [](const auto& m) { return m ? nlohmann::json(*m).dump() : std::string(); };
    return a.note_id == b.note_id && a.pitch_midi == b.pitch_midi && a.cents_offset == b.cents_offset && std::abs(a.start_sec - b.start_sec) < 1e-9 &&
           std::abs(a.duration_sec - b.duration_sec) < 1e-9 && a.velocity == b.velocity && a.confidence == b.confidence && a.source == b.source &&
           curve(a.pitch_contour) == curve(b.pitch_contour) && meta(a.instrument_meta) == meta(b.instrument_meta);
}

static double now_ms() { return double(juce::Time::currentTimeMillis()); }

// Edits a project until it is killed: a note every 100 ms, its id the time it was made.
static int editor(const juce::File& folder) {
    const juce::ScopedJuceInitialiser_GUI juce_;
    te::Engine engine(std::make_unique<te::PropertyStorage>("f0craft-files-test"), nullptr, std::make_unique<Behaviour>());
    auto pr = Project::empty(engine);
    pr->add_midi_track("Part");
    if (!pr->save_to(folder)) return 1;
    for (int i = 0;; ++i) {
        auto* n = pr->parts[0].clip->getSequence().addNote(60 + i % 12, te::BeatPosition::fromBeats(i * 0.25), te::BeatDuration::fromBeats(0.2), 80, 0,
                                                           &pr->edit->getUndoManager());
        put_details(*n, {.note_id = std::to_string(std::int64_t(now_ms())), .pitch_midi = 60, .confidence = 1, .source = "human_edit"});
        juce::MessageManager::getInstance()->runDispatchLoopUntil(100);
    }
}

int main(int argc, char** argv) {
    if (argc == 3 && std::strcmp(argv[1], "editor") == 0) return editor(juce::File(argv[2]));

    const auto data = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("f0craft-files-test-" + juce::String::toHexString(juce::Random().nextInt64()));
    const auto projects = data.getChildFile("projects");

    // A name with / or .. stays a folder in projects.
    for (const char* name : {"../../etc", "..", ".", "a/b", "/", "", "a/../..", "..\\x", "Blues in A"}) {
        const auto f = Project::folder_for(data, name);
        assert(f.getParentDirectory() == projects);
        assert(f.getFileName() != ".." && f.getFileName() != "." && !f.getFileName().containsAnyOf("/\\"));
    }
    assert(Project::folder_for(data, "Blues in A").getFileName() == "Blues in A");

    {
        const juce::ScopedJuceInitialiser_GUI juce_;
        te::Engine engine(std::make_unique<te::PropertyStorage>("f0craft-files-test"), nullptr, std::make_unique<Behaviour>());

        // Every field of every note, saved and opened again.
        Song song{{"s", "Three", ""}, {}};
        song.doc.metadata.duration_sec = 10;
        song.doc.global_analysis.tempo = umds::Tempo{.bpm = 90};
        for (int p = 0; p < 3; ++p) {
            umds::Track t{.track_id = "t" + std::to_string(p), .role = "melody", .instrument = "guitar", .provenance = "algorithmic", .algorithm = "basic_pitch"};
            for (int i = 0; i < 4; ++i)
                t.notes.push_back({.note_id = t.track_id + "n" + std::to_string(i), .pitch_midi = 60 + i, .cents_offset = -7.5 + p, .start_sec = i * 0.5, .duration_sec = 0.4,
                                   .velocity = i == 2 ? std::optional<int>() : 70 + i, .confidence = 0.3 + 0.1 * i, .source = "basic_pitch",
                                   .pitch_contour = std::vector<umds::ContourPoint>{{0, 261.6, 3}, {0.01, 262, -4.5}},
                                   .instrument_meta = umds::InstrumentMeta{.instrument = "harmonica", .hole = 4, .breath = "blow", .bend_semitones = 0.5}});
            song.doc.tracks.push_back(t);
        }
        const auto folder = Project::folder_for(data, "Three");
        {
            auto pr = Project::from_song(engine, song);
            pr->set_speed(0.5);
            assert(pr->save_to(folder));
        }
        assert(folder.getChildFile("project.f0craft").existsAsFile() && !Project::newer_autosave(folder));
        auto back = Project::open(engine, folder);
        assert(back && back->parts.size() == 3 && back->keys && back->tracks().size() == 4);
        assert(back->bpm == 90 && back->speed() == 0.5 && back->length() == song.doc.metadata.duration_sec);
        for (std::size_t p = 0; p < 3; ++p) {
            const auto notes = back->parts[p].clip->getSequence().getNotes();
            assert(std::size_t(notes.size()) == song.doc.tracks[p].notes.size());
            for (int i = 0; i < notes.size(); ++i) assert(same(song.doc.tracks[p].notes[std::size_t(i)], note_of(*notes[i], 0, back->bpm)));
        }
    }

    // Killed while editing: the autosave has all but the last seconds.
    const auto folder = Project::folder_for(data, "Killed");
    const std::string path = folder.getFullPathName().toStdString();
    char* args[] = {argv[0], const_cast<char*>("editor"), const_cast<char*>(path.c_str()), nullptr};
    pid_t pid = 0;
    assert(posix_spawn(&pid, argv[0], nullptr, nullptr, args, environ) == 0);
    juce::Thread::sleep(8000);
    const double killed = now_ms();
    kill(pid, SIGKILL);
    int status = 0;
    waitpid(pid, &status, 0);
    assert(WIFSIGNALED(status));
    assert(Project::newer_autosave(folder));
    {
        const juce::ScopedJuceInitialiser_GUI juce_;
        te::Engine engine(std::make_unique<te::PropertyStorage>("f0craft-files-test"), nullptr, std::make_unique<Behaviour>());
        auto pr = Project::open(engine, folder, true);
        assert(pr && pr->parts.size() == 1);
        double last = 0;
        for (auto* n : pr->parts[0].clip->getSequence().getNotes()) last = std::max(last, std::stod(note_of(*n, 0, pr->bpm).note_id));
        std::printf("lost %.1f s\n", (killed - last) / 1000);
        assert(last > 0 && killed - last <= 10'000);
    }
    data.deleteRecursively();
    return 0;
}
