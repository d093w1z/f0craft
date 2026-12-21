// The piano roll edits a library part and a MIDI clip of a project alike: the same five edits, and their
// undo, give the same notes through both, every field.
#include "project.hpp"
#include "sheet.hpp"

#include <nlohmann/json.hpp>

#include <cassert>
#include <cmath>
#include <map>

using namespace f0craft;
using namespace f0craft::desk;

// Every field of every note, by id; times to the nanosecond.
static std::string notes(Sheet& s) {
    std::map<std::string, nlohmann::json> by_id;
    for (const auto& n : s.now()->notes) {
        nlohmann::json j = *n;
        j["start_sec"] = std::round(n->start_sec * 1e9) / 1e9, j["duration_sec"] = std::round(n->duration_sec * 1e9) / 1e9;
        by_id[n->note_id] = j;
    }
    return nlohmann::json(by_id).dump();
}

static Notes::value_type note(std::string id, int pitch, double start, double length, bool detailed) {
    umds::Note n;
    n.note_id = std::move(id), n.pitch_midi = pitch, n.start_sec = start, n.duration_sec = length;
    if (detailed) {
        n.cents_offset = -12.5, n.velocity = 77, n.confidence = .42, n.source = "pyin";
        n.pitch_contour = std::vector<umds::ContourPoint>{{0, 440, -3}, {.05, 438.5, -9}};
        n.instrument_meta = umds::InstrumentMeta{.instrument = "harmonica", .hole = 4, .breath = "draw", .bend_semitones = .5};
    } else {
        n.confidence = 1, n.source = "human_edit";
    }
    return std::make_shared<const umds::Note>(std::move(n));
}

// Like the roll: a changed note is a new one, the rest stay as they are.
static Draft with(const Sheet& s, const std::string& id, const std::function<void(umds::Note&)>& how) {
    auto d = *const_cast<Sheet&>(s).now();
    for (auto& p : d.notes)
        if (p->note_id == id) { auto n = *p; how(n); p = std::make_shared<const umds::Note>(std::move(n)); }
    return d;
}

int main() {
    const juce::ScopedJuceInitialiser_GUI juce_;
    te::Engine engine(std::make_unique<te::PropertyStorage>("f0craft-roll-test"), nullptr, std::make_unique<Behaviour>());
    auto pr = Project::empty(engine, 96);
    auto& p = *pr;
    p.add_midi_track("Lead");
    auto clip = p.parts.back().clip;
    // Another clip on the same track: its notes are only drawn faint.
    auto second = p.parts[0].track->insertMIDIClip("More", {te::TimePosition::fromSeconds(40), te::TimePosition::fromSeconds(44)}, nullptr);

    Draft start{{note("a", 60, 0, .5, true), note("b", 64, .5, .25, true), note("c", 67, 1, 1, false)}, {}, {}};
    auto part = part_sheet(start);
    auto onto = clip_sheet(*clip, p.bpm);
    onto->change(start, "Notes");
    assert(notes(*part) == notes(*onto));

    const auto both = [&](const std::string& what, const std::function<Draft(const Sheet&)>& make) {
        part->change(make(*part), what), onto->change(make(*onto), what);
        assert(notes(*part) == notes(*onto));
    };
    both("Add note", [](const Sheet& s) { auto d = *const_cast<Sheet&>(s).now(); d.notes.push_back(note("d", 72, 2.25, .125, false)); return d; });
    both("Move note", [](const Sheet& s) { return with(s, "a", [](umds::Note& n) { n.start_sec = 3.5; }); });
    both("Change pitch", [](const Sheet& s) { return with(s, "b", [](umds::Note& n) { n.pitch_midi = 65, n.cents_offset = 0, n.pitch_contour.reset(), n.source = "human_edit", n.confidence = 1; }); });
    both("Remove note", [](const Sheet& s) { auto d = *const_cast<Sheet&>(s).now(); std::erase_if(d.notes, [](const auto& n) { return n->note_id == "c"; }); return d; });
    both("Change length", [](const Sheet& s) { return with(s, "d", [](umds::Note& n) { n.duration_sec = .75, n.velocity = 101; }); });

    // The unchanged note kept every field it had.
    for (const auto& n : onto->now()->notes) if (n->note_id == "a") assert(n->pitch_contour && n->pitch_contour->size() == 2 && n->instrument_meta && n->instrument_meta->hole == 4 && n->confidence == .42);
    assert(onto->now()->notes.size() == 3);

    // Their histories, the nearest first; back and forth alike.
    const auto steps = part->undo_steps();
    assert(steps.size() == 5 && steps[0] == "Change length" && onto->undo_steps()[0] == "Change length");
    part->back(3), onto->back(3);
    assert(notes(*part) == notes(*onto));
    assert(part->redo_steps()[0] == "Change pitch" && onto->redo_steps()[0] == "Change pitch");
    part->forward(1), onto->forward(1);
    assert(notes(*part) == notes(*onto));
    part->forward(2), onto->forward(2);
    assert(notes(*part) == notes(*onto));

    // The clip changed elsewhere (the project's undo): read again.
    p.undo();
    assert(notes(*onto) != notes(*part));
    p.redo();
    assert(notes(*part) == notes(*onto));

    // Hiding unsure notes reads the same confidence from both.
    std::size_t unsure_part = 0, unsure_clip = 0;
    for (const auto& n : part->now()->notes) unsure_part += n->confidence < .5;
    for (const auto& n : onto->now()->notes) unsure_clip += n->confidence < .5;
    assert(unsure_part == 1 && unsure_clip == 1);

    // The track's other clip, faint.
    {
        auto d = start;
        d.notes = {note("x", 50, 41, 1, false)};
        auto more = clip_sheet(*second, p.bpm);
        more->change(d, "Notes");
        const auto faint = onto->others();
        assert(faint.size() == 1 && faint[0]->note_id == "x" && std::abs(faint[0]->start_sec - 41) < 1e-9);
        assert(more->others().size() == 3);
    }
    std::puts("roll_test: ok");
    return 0;
}
