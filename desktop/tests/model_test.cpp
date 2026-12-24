// The window's model without a window: a song of a made-up library plays through its project on a pretend
// sound card, its speed changes while it plays, and it stops. Two takes, of the part chosen, and song time
// goes on without a jump. The first song opens at once; a count-in in the middle of it is only clicks.
#include "portable.hpp"
#include "model.hpp"

#include <tracktion_graph/tracktion_graph.h>

#include <sqlite3.h>

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace f0craft;
using namespace f0craft::desk;
using nlohmann::json;

// After Tracktion on the pretend card: what the period plays, clicks and Tracktion together (the hosted device
// gives its callbacks one buffer, in and out), and where Tracktion was in its timeline (samples) at each sample.
struct Tap final : juce::AudioIODeviceCallback {
    static constexpr std::size_t kMax = 48000 * 30;
    std::atomic<te::EditPlaybackContext*> context{nullptr};
    std::vector<float> in = std::vector<float>(kMax);
    std::vector<double> pos = std::vector<double>(kMax, -1e9);
    std::atomic<std::size_t> n{0};
    void audioDeviceAboutToStart(juce::AudioIODevice*) override {}
    void audioDeviceStopped() override {}
    void audioDeviceIOCallbackWithContext(const float* const* i, int ins, float* const* o, int outs, int k, const juce::AudioIODeviceCallbackContext&) override {
        for (int c = 0; c < outs; ++c) std::fill(o[c], o[c] + k, 0.0f);
        auto* c = context.load();
        const auto s = n.load();
        if (!c || s + std::size_t(k) > kMax) return;
        auto* ph = c->getNodePlayHead();  // Tracktion played this period just before
        const bool on = ph && ph->isPlaying();
        const auto start = on ? ph->referenceSamplePositionToTimelinePosition(ph->getReferenceSampleRange().getStart()) : 0;
        for (int j = 0; j < k; ++j) in[s + std::size_t(j)] = ins > 1 ? 0.5f * (i[0][j] + i[1][j]) : ins > 0 ? i[0][j] : 0, pos[s + std::size_t(j)] = on ? double(start + j) : -1e9;
        n.store(s + std::size_t(k));
    }
};

static void wait(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

static void library(const std::string& file) {
    umds::Document doc;
    doc.song_id = "s1", doc.metadata.title = "Made up", doc.metadata.duration_sec = 30, doc.metadata.source_type = "midi";
    doc.global_analysis.tempo = umds::Tempo{.bpm = 120};
    const auto part = [](const char* id, const char* inst, int pitch) {
        umds::Track t{id, "melody", inst, "algorithmic", {}, {}, {}, {}, {}};
        for (int i = 0; i < 50; ++i) t.notes.push_back({.note_id = std::string(id) + std::to_string(i), .pitch_midi = pitch + i % 5, .start_sec = 0.5 * i, .duration_sec = 0.4, .velocity = 90, .confidence = 0.9, .source = "test"});
        return json(t).dump();
    };
    sqlite3* db = nullptr;
    assert(sqlite3_open(file.c_str(), &db) == SQLITE_OK);
    const auto sql = "CREATE TABLE songs (song_id TEXT, title TEXT, audio_path TEXT, artist TEXT, source_type TEXT, musical_key TEXT, bpm REAL, created_at TEXT, document_payload TEXT);"
                     "CREATE TABLE tracks (song_id TEXT, track_id TEXT, role TEXT, umds_payload TEXT);"
                     "INSERT INTO songs VALUES ('s1', 'Made up', '', '', 'midi', 'C', 120, '2026-01-01', '" + json(doc).dump() + "');"
                     "INSERT INTO tracks VALUES ('s1', 'bass_1', 'melody', '" + part("bass_1", "bass", 40) + "');"
                     "INSERT INTO tracks VALUES ('s1', 'vocals_1', 'melody', '" + part("vocals_1", "vocals", 64) + "');";
    char* err = nullptr;
    if (sqlite3_exec(db, sql.c_str(), nullptr, nullptr, &err) != SQLITE_OK) std::printf("%s\n", err), std::abort();
    sqlite3_close(db);
}

int main() {
    const juce::ScopedJuceInitialiser_GUI juce_;
    std::setvbuf(stdout, nullptr, _IOLBF, 4096);
    const auto dir = juce::File::createTempFile("f0craft-model");
    dir.createDirectory();
    const auto home = dir.getFullPathName().toStdString();
    // Nothing of the user's is read or written, and no server is started or reached.
    setenv("HOME", home.c_str(), 1), setenv("F0CRAFT_DATA", (home + "/data").c_str(), 1), setenv("F0CRAFT_CONFIG", (home + "/config").c_str(), 1);
    setenv("F0CRAFT_ROOT", home.c_str(), 1), setenv("F0CRAFT_API_PORT", "9", 1);
    library(home + "/library.sqlite");
    {
        Model m({.silent = true, .library = home + "/library.sqlite", .song = "s1"});
        assert(m.first_start());
        // In the Welcome block the choice is the one Setup makes: the same call, the same saved setting.
        m.choose_audio("Mic:capture_1", "Speakers");
        assert(m.prefs->getValue("audioInput") == "Mic:capture_1" && m.prefs->getValue("audioOutput") == "Speakers");
        assert(m.first_start());  // choosing does not end the Welcome block
        m.choose_audio("", "");
        assert(m.prefs->getValue("audioInput").isEmpty() && m.prefs->getValue("audioOutput").isEmpty());
        m.finish_welcome();
        assert(!m.first_start());
        const auto until = [&](auto done, const char* what) {
            for (int i = 0; !done(); ++i) {
                if (i == 5000) std::printf("waited 10 s for %s\n", what);
                assert(i < 5000);
                m.frame(), wait(2);
            }
        };
        until([&] { return m.part && m.project() && m.blocked().empty(); }, "the song");
        assert(m.track_id == "vocals_1");
        std::printf("  the first song opened in %.0f ms\n", m.opened_ms);
        assert(m.opened_ms < 200);

        // Song time at the sample clock: the jam's, as the window shows it, and Tracktion's, as the microphone's notes get it.
        std::vector<std::pair<double, double>> shown, heard;
        const auto look = [&] {
            m.frame();
            if (!m.now || m.now->state != "playing") return;
            if (const auto& j = m.now->jam; j && (shown.empty() || shown.back().first != m.now->clock)) shown.push_back({m.now->clock, j->song_time()});
            if (const auto& i = m.now->input; i && i->song_time && (heard.empty() || heard.back().first != i->at)) heard.push_back({i->at, *i->song_time});
        };
        const auto run = [&](double sec) {
            const double from = m.now->clock;
            while (m.now->clock < from + sec) look(), wait(2);
        };
        m.play();
        until([&] { return m.now && m.now->state == "playing"; }, "the count-in");
        assert(m.project()->playing());
        for (const auto& p : m.project()->parts) assert(p.track->isMuted(false) == (p.clip->getName() != "vocals_1"));
        run(2.5);
        m.set_speed(0.8);
        run(3);
        m.stop();
        until([&] { return m.waiting.size() >= 2 && !m.playing; }, "two takes");
        wait(500), m.frame();
        assert(m.waiting.size() == 2 && !m.project()->playing());

        // Between two reports song time moves by what the time between them makes at either speed.
        const auto worst = [](const std::vector<std::pair<double, double>>& s) {
            double w = 0;
            for (std::size_t i = 1; i < s.size(); ++i) {
                const double dt = s[i].first - s[i - 1].first, ds = s[i].second - s[i - 1].second;
                w = std::max(w, ds < 0.8 * dt ? 0.8 * dt - ds : ds > dt ? ds - dt : 0.0);
            }
            return w * 1000;
        };
        std::printf("  %zu reports shown, %zu heard; song time jumps at most %.2f ms shown, %.2f ms heard\n", shown.size(), heard.size(), worst(shown), worst(heard));
        assert(shown.size() > 200 && heard.size() > 200);
        assert(worst(shown) < 10 && worst(heard) < 10);

        // The takes wait in the folder, for the library that isn't there: of the part chosen.
        int takes = 0;
        for (const auto& f : juce::File(home + "/data/takes-waiting-desktop").findChildFiles(juce::File::findFiles, false, "*.json")) {
            const auto t = f.loadFileAsString();
            assert(t.contains("vocals_1") && !t.contains("bass_1"));
            ++takes;
        }
        std::printf("  %d takes in the folder\n", takes);
        assert(takes == 2);

        // A count-in at bar 5: only its clicks sound until the place, then the part's first note, on time.
        Tap tap;
        auto& devices = m.project()->engine.getDeviceManager().deviceManager;
        auto* tracktion = (juce::AudioIODeviceCallback*)&m.project()->engine.getDeviceManager();  // a private base
        devices.removeAudioCallback(tracktion);  // the callbacks after the first go last to first
        devices.addAudioCallback(&tap), devices.addAudioCallback(tracktion);
        m.set_speed(1);
        wait(100), m.frame();
        const double from = 8, sr = 48000;
        m.play(Loop{from, 0});
        tap.context.store(m.project()->edit->getTransport().getCurrentPlaybackContext());
        until([&] { return m.now && m.now->state == "playing" && m.project()->song_time() > from + 0.6; }, "bar 5");
        m.stop();
        until([&] { return !m.playing; }, "the stop");
        devices.removeAudioCallback(&tap);
        double longest = 0, began = 0, last = -1, onset = -1;
        int clicks = 0;
        const std::size_t n = tap.n.load();
        for (std::size_t g = 0; g < n; ++g) {
            const double t = tap.pos[g] / sr;
            if (tap.pos[g] < -1e8 || std::abs(tap.in[g]) < 1e-3f) continue;
            if (t < from - 0.005) {
                if (t - last > 0.005) began = t, ++clicks;
                last = t, longest = std::max(longest, t - began);
            } else if (onset < 0) onset = t;
        }
        std::printf("  count-in at %.0f s: %d sounds before it, the longest %.1f ms; the first note at %+.2f ms\n", from, clicks, longest * 1000, (onset - from) * 1000);
        assert(clicks >= 3 && longest < 0.02);
        assert(onset > 0 && std::abs(onset - from) < 0.005);

        // Projects: new, a track, saved, opened again; one from a song leaves the library as it was.
        const auto lib = juce::File(home + "/library.sqlite"), before = juce::File(home + "/library-before.sqlite");
        assert(lib.copyFileTo(before));
        const auto mine = juce::File(home + "/data/projects/Mine");
        const auto project = [&] { return const_cast<Project*>(m.project()); };
        int asked = 0;
        m.ask_unsaved = [&](std::function<void(int)> then) { ++asked, then(0); };
        m.new_project();
        until([&] { return m.own() && m.project(); }, "the new project");
        wait(400);
        assert(!m.unsaved() && m.project()->keys);
        const auto tracks = m.project()->tracks().size();
        project()->add_midi_track("Piano");
        wait(100);  // Tracktion says it changed on the message loop
        assert(m.unsaved());
        m.new_project();  // asked once, and the answer was to stay
        assert(asked == 1 && m.unsaved());
        assert(m.save_project_as("Mine") && mine.getChildFile("project.f0craft").existsAsFile() && !m.unsaved());
        m.open_project(mine);
        until([&] { return m.own() && m.project() && m.project()->folder() == mine; }, "the project again");
        assert(m.project()->tracks().size() == tracks + 1 && m.recent().size() == 1 && asked == 1);

        {  // what the record button shows
            assert(!m.any_armed() && !m.recording());
            auto* t = m.project()->tracks().getFirst();
            project()->set_arm(*t, true);
            assert(m.any_armed());
            m.record();
            assert(m.recording());
            m.record();
            assert(!m.recording());
            project()->set_arm(*t, false);
            assert(!m.any_armed());
        }
        m.open_song("s1");
        until([&] { return m.doc && !m.own() && m.project(); }, "the song again");
        m.project_from_song("s1");
        until([&] { return m.own() && !m.song(); }, "the project from the song");
        assert(juce::File(home + "/data/projects/Made up/project.f0craft").existsAsFile() && m.project()->keys && !m.project()->parts.empty());
        assert(lib.hasIdenticalContentTo(before));
        m.remove_project(mine);
        assert(!mine.exists() || !m.own());
    }
    {
        Model again({.silent = true, .library = home + "/library.sqlite", .song = "s1"});
        assert(!again.first_start());
    }
    dir.deleteRecursively();
    std::printf("model_test passed\n");
}
