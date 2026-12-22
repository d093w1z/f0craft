// Practising: one take, stored by the API against a song, is scored here the same against the song and against
// a project made from it (notes hidden, one corrected that stays, one missed, one wrong, one extra, begun later).
#include "practice.hpp"

#include <cassert>
#include <cmath>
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

static const char* kScript = R"(import json, sys, uuid
from pathlib import Path
from fastapi.testclient import TestClient
from api.main import create_app

out = Path(sys.argv[1])
d = json.loads(Path('test-data/umds/spec_example.f0c').read_text())
d['tracks'][0]['notes'] = [{'note_id': f'r{i}', 'pitch_midi': 60 + i % 7, 'cents_offset': 0, 'start_sec': 0.5 + 0.5 * i, 'duration_sec': 0.4,
                            'velocity': 80, 'confidence': 0.3 if i in (3, 5) else 0.9, 'source': 'human_edit' if i == 5 else 'basic_pitch'} for i in range(16)]
(out / 'song.f0c').write_text(json.dumps(d))
(out / 'data').mkdir()
api = TestClient(create_app(out / 'data', tutor=lambda *a: None), base_url='http://localhost')
with (out / 'song.f0c').open('rb') as f:
    song_id = api.post('/api/v1/songs/import', files={'file': ('song.f0c', f)}).json()['song_id']
doc = api.get(f'/api/v1/songs/{song_id}').json()
ref = next(t for t in doc['tracks'] if len(t['notes']) == 16)
played = [(n['pitch_midi'] + (1 if i == 7 else 0), n['start_sec'] + (0.02, -0.03, 0.05, 0.0)[i % 4]) for i, n in enumerate(ref['notes']) if i != 9 and n['start_sec'] < 7]
played.append((90, 4.1))
take = {'track_id': 'user_take', 'role': 'user_take', 'instrument': 'midi_keyboard', 'provenance': 'live_capture', 'algorithm': 'usb_midi',
        'notes': [{'note_id': f'n{i}', 'pitch_midi': p, 'cents_offset': 0, 'start_sec': t, 'duration_sec': 0.3, 'velocity': 90, 'confidence': 1,
                   'source': 'usb_midi'} for i, (p, t) in enumerate(played)]}
body = {'take_id': str(uuid.uuid4()), 'song_id': song_id, 'reference_track_id': ref['track_id'], 'mode': 'jam_sync', 'instrument': 'midi', 'user_take': take,
        'loop_start_sec': 0, 'loop_end_sec': 0, 'min_confidence': 0.5, 'start_sec': 1.2, 'end_sec': 7.0, 'playback_rate': 1, 'telemetry': {'passes': 1}}
r = api.post('/api/v1/sessions', json=body)
assert r.status_code == 201, r.text
stored = api.get(f'/api/v1/sessions/{body["take_id"]}/report').json()
(out / 'out.json').write_text(json.dumps({'doc': doc, 'body': body, 'stored': stored['report']}))
)";

int main() {
    const juce::ScopedJuceInitialiser_GUI juce_;
    te::Engine engine(std::make_unique<te::PropertyStorage>("f0craft-practise-test"), nullptr, std::make_unique<Behaviour>());

    const std::string dir = std::string(std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp") + "/f0craft-practise-test";
    assert(std::system(("rm -rf " + dir + " && mkdir -p " + dir).c_str()) == 0);
    std::ofstream(dir + "/practise.py") << kScript;
    assert(std::system((std::string("cd ") + F0CRAFT_ROOT + " && PYTHONPATH=. .venv/bin/python " + dir + "/practise.py " + dir).c_str()) == 0);
    std::ifstream in(dir + "/out.json");
    const auto all = json::parse(in);
    const auto& body = all["body"];
    const auto& stored = all["stored"];
    const auto id = body["take_id"].get<std::string>();

    Song song{{"s", "Practice", ""}, all["doc"].get<umds::Document>()};
    const umds::Track* ref = nullptr;
    for (const auto& t : song.doc.tracks) if (t.track_id == body["reference_track_id"].get<std::string>()) ref = &t;
    assert(ref);
    const auto& s = stored["summary"];
    assert(s["matched"].get<int>() > 0 && s["missed"].get<int>() > 0 && s["extra"].get<int>() > 0);

    const auto of_song = score_take(*ref, body, id);
    assert(same(of_song["report"], stored));

    auto pr = Project::from_song(engine, song);
    te::AudioTrack* track = nullptr;
    for (auto& p : pr->parts) if (p.clip->getName().toStdString() == ref->track_id) track = p.track.get();
    assert(track);
    const auto part = part_of(*pr, *track);
    assert(part.notes.size() == ref->notes.size());
    const auto of_project = score_take(part, body, id);
    assert(same(of_project["report"], stored));

    // Kept in the project's folder, and read back.
    const juce::File folder(dir + "/project");
    json row = {{"session_id", id}, {"created_at", "2026-12-22T10:00:00+00:00"}, {"report", of_project["report"]}};
    assert(keep_take(folder, row));
    const auto back = takes_of(folder);
    assert(back.size() == 1 && same(back[0]["report"], stored));
    return 0;
}
