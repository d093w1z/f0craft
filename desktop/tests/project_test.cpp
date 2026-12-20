// A project made from a song of three parts: a note moved and split, then undone, says all it said.
#include "project.hpp"

#include <nlohmann/json.hpp>

#include <cassert>
#include <cmath>
#include <cstring>

using namespace f0craft;
using namespace f0craft::desk;

static bool same(const umds::Note& a, const umds::Note& b) {
    const auto curve = [](const auto& c) { return c ? nlohmann::json(*c).dump() : std::string(); };
    const auto meta = [](const auto& m) { return m ? nlohmann::json(*m).dump() : std::string(); };
    return a.note_id == b.note_id && a.pitch_midi == b.pitch_midi && a.cents_offset == b.cents_offset && std::abs(a.start_sec - b.start_sec) < 1e-9 &&
           std::abs(a.duration_sec - b.duration_sec) < 1e-9 && a.velocity == b.velocity && a.confidence == b.confidence && a.source == b.source &&
           curve(a.pitch_contour) == curve(b.pitch_contour) && meta(a.instrument_meta) == meta(b.instrument_meta);
}

int main() {
    const juce::ScopedJuceInitialiser_GUI juce_;
    te::Engine engine(std::make_unique<te::PropertyStorage>("f0craft-project-test"), nullptr, std::make_unique<Behaviour>());

    Song song{{"s", "Three", ""}, {}};
    song.doc.metadata.duration_sec = 10;
    song.doc.global_analysis.tempo = umds::Tempo{.bpm = 90};
    for (int p = 0; p < 3; ++p) {
        umds::Track t{.track_id = "t" + std::to_string(p), .role = "melody", .instrument = "harmonica", .provenance = "algorithmic", .algorithm = "basic_pitch"};
        for (int i = 0; i < 4; ++i)
            t.notes.push_back({.note_id = t.track_id + "n" + std::to_string(i), .pitch_midi = 60 + i, .cents_offset = -7.5 + p, .start_sec = i * 0.5, .duration_sec = 0.4,
                               .velocity = i == 2 ? std::optional<int>() : 70 + i, .confidence = 0.3 + 0.1 * i, .source = "basic_pitch",
                               .pitch_contour = std::vector<umds::ContourPoint>{{0, 261.6, 3}, {0.01, 262, -4.5}},
                               .instrument_meta = umds::InstrumentMeta{.instrument = "harmonica", .hole = 4, .breath = "blow", .bend_semitones = 0.5}});
        song.doc.tracks.push_back(t);
    }

    auto pr = Project::from_song(engine, song);
    assert(pr->parts.size() == 3);
    assert(pr->tracks().size() == 4);  // and the keys
    const auto check = [&] {
        for (std::size_t p = 0; p < 3; ++p) {
            const auto notes = pr->parts[p].clip->getSequence().getNotes();
            assert(std::size_t(notes.size()) == song.doc.tracks[p].notes.size());
            for (int i = 0; i < notes.size(); ++i) assert(same(song.doc.tracks[p].notes[std::size_t(i)], note_of(*notes[i], 0, pr->bpm)));
        }
    };
    check();

    auto& um = pr->edit->getUndoManager();
    auto& list = pr->parts[1].clip->getSequence();
    auto* n = list.getNote(2);
    um.beginNewTransaction();
    n->setStartAndLength(n->getStartBeat() + te::BeatDuration::fromBeats(1), n->getLengthBeats(), &um);  // moved
    um.beginNewTransaction();
    const auto half = te::BeatDuration::fromBeats(n->getLengthBeats().inBeats() / 2);
    auto* right = list.addNote(*n, &um);  // split in two
    assert(right);
    right->setStartAndLength(n->getStartBeat() + half, half, &um);
    n->setStartAndLength(n->getStartBeat(), half, &um);
    assert(list.getNumNotes() == 5);
    pr->undo();
    assert(list.getNumNotes() == 4);
    pr->undo();
    check();
    pr->redo(), pr->redo();
    assert(list.getNumNotes() == 5);
    pr->undo(), pr->undo();
    check();

    auto blank = Project::empty(engine, 100);
    assert(blank->parts.empty() && blank->tracks().size() == 1);
    blank->add_midi_track("Piano");
    blank->add_audio_track("Voice");
    assert(blank->tracks().size() == 3 && blank->tracks().getLast() == blank->keys.get());
    blank->go_to(4), blank->set_speed(0.5);
    assert(std::abs(blank->song_time() - 4) < 1e-6);
    std::puts("ok");
}
