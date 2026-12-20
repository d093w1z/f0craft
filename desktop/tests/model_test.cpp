// The window's model without a window: a song of a made-up library plays through its project on a pretend
// sound card, its speed changes while it plays, and it stops. Two takes, of the part chosen, and song time
// goes on without a jump.
#include "model.hpp"

#include <sqlite3.h>

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace f0craft;
using namespace f0craft::desk;
using nlohmann::json;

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
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    const auto dir = juce::File::createTempFile("f0craft-model");
    dir.createDirectory();
    const auto home = dir.getFullPathName().toStdString();
    // Nothing of the user's is read or written, and no server is started or reached.
    setenv("HOME", home.c_str(), 1), setenv("F0CRAFT_DATA", (home + "/data").c_str(), 1), setenv("F0CRAFT_CONFIG", (home + "/config").c_str(), 1);
    setenv("F0CRAFT_ROOT", home.c_str(), 1), setenv("F0CRAFT_API_PORT", "9", 1);
    library(home + "/library.sqlite");
    {
        Model m({.silent = true, .library = home + "/library.sqlite", .song = "s1"});
        const auto until = [&](auto done, const char* what) {
            for (int i = 0; !done(); ++i) {
                if (i == 5000) std::printf("waited 10 s for %s\n", what);
                assert(i < 5000);
                m.frame(), wait(2);
            }
        };
        until([&] { return m.part && m.project() && m.blocked().empty(); }, "the song");
        assert(m.track_id == "vocals_1");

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
    }
    dir.deleteRecursively();
    std::printf("model_test passed\n");
}
