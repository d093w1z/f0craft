// Fit to my instrument: a take played an octave lower, with the part moved down with it, scores through the API
// as the written one does, and the desktop's scorer moves the part the same way. The shift moves the notes the roll,
// the tab and the sound get by exactly its half steps, the chords with them, and stays with the song. The
// suggestion is the phone's: for the tunes of MusicTest.kt, its values; for the demo song of test-data, the phone's
// rules (Songs.kt: trouble, bestOctave, bestHarp) written out here line for line, over the harp and guitar spots.
#include "portable.hpp"
#include "model.hpp"
#include "practice.hpp"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>

using namespace f0craft;
using namespace f0craft::desk;
using nlohmann::json;

static bool same(const json& a, const json& b, const std::string& at = "report") {
    const auto no = [&](const std::string& why) { std::cerr << at << ": " << why << "\n"; return false; };
    if (a.is_number() && b.is_number()) return std::abs(a.get<double>() - b.get<double>()) <= 0.1 || no(a.dump() + " and " + b.dump());
    if (a.type() != b.type()) return no(a.dump() + " and " + b.dump());
    if (a.is_object()) {
        if (a.size() != b.size()) return no("fields " + std::to_string(a.size()) + " and " + std::to_string(b.size()));
        for (const auto& [k, v] : a.items()) {
            if (!b.contains(k)) return no("no " + k);
            if (!same(v, b[k], at + "." + k)) return false;
        }
        return true;
    }
    if (a.is_array()) {
        if (a.size() != b.size()) return no(std::to_string(a.size()) + " and " + std::to_string(b.size()) + " items");
        for (std::size_t i = 0; i < a.size(); ++i) if (!same(a[i], b[i], at + "[" + std::to_string(i) + "]")) return false;
        return true;
    }
    return a == b || no(a.dump() + " and " + b.dump());
}

// --- the phone's rules ---
static int trouble_kt(int pitch, const std::string& kind, const std::string& key) {
    if (kind == "harmonica") { const auto s = harp_spot(pitch, key); return s ? (s->bend < 0 ? 5 : 0) : 100; }
    if (kind == "guitar") { const auto s = guitar_spot(pitch); return s ? (s->second > 12 ? 1 : 0) : 100; }
    if (kind == "keyboard") return pitch >= 21 && pitch <= 108 ? 0 : 100;
    return 0;
}
static int cost_kt(const std::vector<int>& p, int o, const std::string& kind, const std::string& key) {
    int c = 0;
    for (int x : p) c += trouble_kt(x + 12 * o, kind, key);
    return c;
}
static int best_octave_kt(const std::vector<int>& p, const std::string& kind, const std::string& key) {  // (-5..5).sortedBy { abs(it) }.minBy { … }
    std::vector<int> os;
    for (int o = -5; o <= 5; ++o) os.push_back(o);
    std::stable_sort(os.begin(), os.end(), [](int a, int b) { return std::abs(a) < std::abs(b); });
    int best = os[0];
    for (int o : os) if (cost_kt(p, o, kind, key) < cost_kt(p, best, kind, key)) best = o;
    return best;
}
static std::string best_harp_kt(const std::vector<int>& p, const std::string& key) {  // (listOf(key) + HARP_KEYS).minBy { … }
    std::vector<std::string> keys{key};
    for (const auto* k : kHarpKeys) keys.push_back(k);
    std::string best = keys[0];
    const auto cost = [&](const std::string& k) { return cost_kt(p, best_octave_kt(p, "harmonica", k), "harmonica", k); };
    for (const auto& k : keys) if (cost(k) < cost(best)) best = k;
    return best;
}

static umds::Document tune(const std::vector<int>& pitches) {
    umds::Document d;
    umds::Track t{"t", "melody", "piano", "algorithmic", {}, {}, {}, {}, {}};
    for (std::size_t i = 0; i < pitches.size(); ++i) t.notes.push_back({.note_id = "n" + std::to_string(i), .pitch_midi = pitches[i], .start_sec = 0.5 * double(i), .duration_sec = 0.4});
    d.tracks.push_back(t);
    return d;
}

static const char* kScript = R"(import json, sys, uuid
from pathlib import Path
from fastapi.testclient import TestClient
from api.main import create_app

out = Path(sys.argv[1])
d = json.loads(Path('test-data/umds/spec_example.f0c').read_text())
d['tracks'][0]['notes'] = [{'note_id': f'r{i}', 'pitch_midi': 60 + i % 7, 'cents_offset': 0, 'start_sec': 0.5 + 0.5 * i, 'duration_sec': 0.4,
                            'velocity': 80, 'confidence': 0.9, 'source': 'basic_pitch'} for i in range(16)]
d['tracks'][0]['notes'][2]['pitch_contour'] = [{'t_offset_sec': 0, 'freq_hz': 329.63, 'cents': 0}, {'t_offset_sec': 0.2, 'freq_hz': 330.5, 'cents': 4.6}]
(out / 'song.f0c').write_text(json.dumps(d))
api = TestClient(create_app(out / 'data', tutor=lambda *a: None), base_url='http://localhost')
with (out / 'song.f0c').open('rb') as f:
    song_id = api.post('/api/v1/songs/import', files={'file': ('song.f0c', f)}).json()['song_id']
doc = api.get(f'/api/v1/songs/{song_id}').json()
ref = next(t for t in doc['tracks'] if len(t['notes']) == 16)

def take(by, transpose):
    played = [(n['pitch_midi'] + by, n['start_sec'] + (0.02, -0.03, 0.05, 0.0)[i % 4]) for i, n in enumerate(ref['notes']) if i != 9]
    t = {'track_id': 'user_take', 'role': 'user_take', 'instrument': 'midi_keyboard', 'provenance': 'live_capture', 'algorithm': 'usb_midi',
         'notes': [{'note_id': f'n{i}', 'pitch_midi': p, 'cents_offset': 0, 'start_sec': s, 'duration_sec': 0.3, 'velocity': 90, 'confidence': 1,
                    'source': 'usb_midi'} for i, (p, s) in enumerate(played)]}
    body = {'take_id': str(uuid.uuid4()), 'song_id': song_id, 'reference_track_id': ref['track_id'], 'mode': 'jam_sync', 'instrument': 'midi', 'user_take': t,
            'loop_start_sec': 0, 'loop_end_sec': 0, 'min_confidence': 0, 'start_sec': 0, 'end_sec': 9.0, 'playback_rate': 1, 'transpose': transpose, 'telemetry': {'passes': 1}}
    r = api.post('/api/v1/sessions', json=body)
    assert r.status_code == 201, r.text
    return body, api.get(f'/api/v1/sessions/{body["take_id"]}/report').json()['report']

written, as_written = take(0, 0)
low, as_low = take(-12, -12)
(out / 'out.json').write_text(json.dumps({'song_id': song_id, 'doc': doc, 'body': low, 'written': as_written, 'low': as_low}))
)";

int main() {
    const juce::ScopedJuceInitialiser_GUI juce_;
    std::setvbuf(stdout, nullptr, _IOLBF, 4096);

    // The phone's values, from MusicTest.kt.
    const std::vector<int> ode{64, 64, 65, 67, 67, 65, 64, 62, 60}, bass{48, 43, 48, 41, 36};
    assert(suggest(tune(ode), "t", 0, "harmonica", "C").octaves.at("t") == 1);
    assert(suggest(tune(ode), "t", 0, "harmonica", "C").harp == "C");
    assert(suggest(tune(ode), "t", 0, "guitar", "C").octaves.at("t") == 0 && suggest(tune(ode), "t", 0, "voice", "C").octaves.at("t") == 0);
    assert(suggest(tune(bass), "t", 0, "guitar", "C").octaves.at("t") == 1);
    assert(suggest(tune({74, 76, 78, 79, 81, 83, 85, 86}), "t", 0, "harmonica", "C").harp == "D");
    // The demo song of test-data: every instrument of the phone, every harmonica, every shift of the song.
    std::ifstream f(std::string(FIT_ROOT) + "/test-data/umds/spec_example.f0c");
    const auto demo = json::parse(f).get<umds::Document>();
    int checked = 0;
    for (const auto* kind : {"guitar", "voice", "keyboard", "harmonica", "chords", "melodic"})
        for (const auto* key : kHarpKeys)
            for (int steps = -6; steps <= 6; ++steps)
                for (const auto& part : demo.tracks) {
                    const auto s = suggest(demo, part.track_id, steps, kind, key);
                    const auto harp = std::string(kind) == "harmonica" ? best_harp_kt(pitches_of(part, steps), key) : std::string(key);
                    assert(s.harp == harp);
                    for (const auto& t : demo.tracks) assert(s.octaves.at(t.track_id) == best_octave_kt(pitches_of(t, steps), kind, harp)), ++checked;
                }
    std::printf("  %d suggestions for the demo song are the phone's\n", checked);
    assert(capo_for("G", "minor", 0) == std::pair(3, std::string("Em")) && capo_for("C", "major", 2) == std::pair(0, std::string("D")) && capo_for("Bb", "major", 0) == std::pair(1, std::string("A")));

    // A take an octave low, scored through the API with the part moved down with it.
    const std::string dir = std::string(std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp") + "/f0craft-fit-panel-test";
    assert(std::system(("rm -rf " + dir + " && mkdir -p " + dir).c_str()) == 0);
    std::ofstream(dir + "/fit.py") << kScript;
    assert(std::system((std::string("cd ") + FIT_ROOT + " && PYTHONPATH=. .venv/bin/python " + dir + "/fit.py " + dir).c_str()) == 0);
    std::ifstream in(dir + "/out.json");
    const auto all = json::parse(in);
    const auto& w = all["written"]["summary"];
    assert(w["matched"].get<int>() > 0 && w["missed"].get<int>() > 0);
    assert(same(all["written"]["summary"], all["low"]["summary"], "summary"));
    assert(all["low"]["transpose"] == -12);
    const auto doc = all["doc"].get<umds::Document>();
    const umds::Track* ref = nullptr;
    for (const auto& t : doc.tracks) if (t.track_id == all["body"]["reference_track_id"].get<std::string>()) ref = &t;
    assert(ref);
    assert(same(score_take(*ref, all["body"], all["body"]["take_id"].get<std::string>())["report"], all["low"]));

    // The part as shown, heard and judged: moved by exactly the shift, and kept with the song.
    const auto song = all["song_id"].get<std::string>(), id = ref->track_id;
    std::map<std::string, umds::Note> written;
    for (const auto& n : ref->notes) written[n.note_id] = n;
    setenv("HOME", dir.c_str(), 1), setenv("F0CRAFT_DATA", (dir + "/data").c_str(), 1), setenv("F0CRAFT_CONFIG", (dir + "/config").c_str(), 1);
    setenv("F0CRAFT_ROOT", dir.c_str(), 1), setenv("F0CRAFT_API_PORT", "9", 1);
    const auto open = [&](Model& m) {
        for (int i = 0; !(m.part && m.part->id == id); ++i) assert(i < 5000), m.frame(), juce::MessageManager::getInstance()->runDispatchLoopUntil(2);
    };
    const auto moved_by = [&](Model& m, int by, const std::string& chord) {
        assert(m.part->notes.size() == written.size() && m.expected().size() == written.size());
        for (const auto& n : m.part->notes) {
            const auto& x = written.at(n->note_id);
            assert(n->pitch_midi == x.pitch_midi + by && n->confidence == x.confidence && n->source == x.source && n->cents_offset == x.cents_offset);
            if (x.pitch_contour) {  // the library here doesn't read it: the server keeps its own
                const auto y = moved(x, by);
                assert(std::abs(y.pitch_contour->back().freq_hz - x.pitch_contour->back().freq_hz * std::pow(2.0, by / 12.0)) < 1e-6 && y.pitch_contour->back().cents == x.pitch_contour->back().cents);
            }
        }
        for (std::size_t i = 0; i < m.expected().size(); ++i) assert(m.expected()[i]->pitch_midi == written.at(m.expected()[i]->note_id).pitch_midi + by);
        assert(m.part->chords.size() == 1 && m.part->chords[0].symbol == chord);
    };
    {
        Model m({.silent = true, .library = dir + "/data/f0craft.sqlite", .song = song});
        open(m);
        moved_by(m, 0, "Cm7");
        m.set_fit(2, {{id, -1}});
        assert(m.shift(id) == -10);
        moved_by(m, -10, "Dm7");
    }
    {
        Model m({.silent = true, .library = dir + "/data/f0craft.sqlite", .song = song});
        open(m);
        assert(m.steps == 2 && m.octaves.at(id) == -1);
        moved_by(m, -10, "Dm7");
        m.set_fit(0, {});
        moved_by(m, 0, "Cm7");
    }
    std::printf("  shifts move the part exactly and stay with the song\n");
    return 0;
}
