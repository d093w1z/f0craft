#include "midi/take_builder.hpp"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace f0craft::midi;

static bool near(double a, double b) { return std::abs(a - b) < 1e-9; }

int main() {
    const std::uint64_t S = 48000;
    std::vector<MidiEvent> ev = {
        {S * 1, EventType::NoteOn, 0, 60, 100, 0},
        {S * 1 + 4800, EventType::NoteOn, 0, 60, 90, 0},       // re-struck while held: first NoteOff was lost
        {S * 1 + 24000, EventType::PitchWheel, 0, 0, 0, 4096},  // +1 semitone at range 2
        {S * 2, EventType::NoteOff, 0, 60, 0, 0},
        {S * 3, EventType::NoteOff, 0, 60, 0, 0},               // orphan off ignored
        {S * 3, EventType::NoteOn, 1, 64, 50, 0},               // other channel, wheel centred, held at end
        {S * 3, EventType::NoteOff, 0, 99, 0, 0},               // orphan off ignored
        {S * 4, EventType::NoteOn, 0, 67, 70, 0},               // wheel still at +4096, held at end
    };
    TakeOptions opt{.origin_sample = S, .end_sample = S * 5};
    auto t = build_take(ev, opt);
    assert(t.provenance == "live_capture" && t.algorithm == "usb_midi" && t.role == "user_take");
    assert(t.notes.size() == 4);

    auto& a = t.notes[0];  // closed at the re-strike, duration uncertain
    assert(a.note_id == "n_0001" && a.pitch_midi == 60 && *a.velocity == 100);
    assert(near(a.start_sec, 0.0) && near(a.duration_sec, 0.1) && !a.pitch_contour && a.confidence == 0.5);

    auto& b = t.notes[1];
    assert(near(b.start_sec, 0.1) && near(b.duration_sec, 0.9) && *b.velocity == 90 && b.confidence == 1.0);
    assert(b.pitch_contour && b.pitch_contour->size() == 1);
    auto& p = b.pitch_contour->front();
    assert(near(p.t_offset_sec, 0.4) && near(p.cents, 100.0) && std::abs(p.freq_hz - 277.1826) < 1e-3);

    auto& c = t.notes[2];
    assert(c.pitch_midi == 64 && !c.pitch_contour && near(c.duration_sec, 2.0) && c.confidence == 0.5);

    auto& d = t.notes[3];
    assert(d.pitch_contour && near(d.pitch_contour->front().t_offset_sec, 0.0));
    assert(near(d.duration_sec, 1.0) && d.confidence == 0.5);

    auto doc = make_take_document(std::move(t), opt, "unit");
    auto j = nlohmann::json(doc);
    assert(j["metadata"]["source_type"] == "live_capture" && j["metadata"]["duration_sec"] == 4.0);
    assert(j["tracks"][0]["notes"][0]["pitch_contour"].is_null());
    assert(doc.song_id.size() == 36 && doc.song_id[14] == '4');

    // Sustain pedal and RPN 0 bend range.
    std::vector<MidiEvent> pv = {
        {S * 1, EventType::Control, 0, 101, 0, 0}, {S * 1, EventType::Control, 0, 100, 0, 0},
        {S * 1, EventType::Control, 0, 6, 12, 0},                // range: 12 semitones
        {S * 1, EventType::Control, 0, 64, 127, 0},              // pedal down
        {S * 1, EventType::NoteOn, 0, 60, 100, 0},
        {S * 2, EventType::NoteOff, 0, 60, 0, 0},                // held by the pedal
        {S * 2, EventType::NoteOn, 0, 62, 100, 0},
        {S * 2 + 24000, EventType::PitchWheel, 0, 0, 0, 4096},   // +6 semitones at range 12
        {S * 3, EventType::NoteOff, 0, 62, 0, 0},
        {S * 3, EventType::NoteOn, 0, 62, 80, 0},                // re-struck under the pedal: not a lost off
        {S * 4, EventType::Control, 0, 64, 0, 0},                // pedal up: 60 ends; 62 still held
        {S * 5, EventType::NoteOff, 0, 62, 0, 0},
    };
    auto u = build_take(pv, {.origin_sample = S, .end_sample = S * 6});
    assert(u.notes.size() == 3);
    assert(u.notes[0].pitch_midi == 60 && near(u.notes[0].duration_sec, 3.0) && u.notes[0].confidence == 1.0);
    assert(near(u.notes[1].duration_sec, 1.0) && u.notes[1].confidence == 1.0);
    assert(near(u.notes[1].pitch_contour->front().cents, 600.0));
    assert(near(u.notes[0].pitch_contour->front().cents, 600.0));  // the sustained note bends too
    assert(near(u.notes[2].duration_sec, 2.0) && u.notes[2].confidence == 1.0);
    std::puts("take_builder_test: ok");
}
