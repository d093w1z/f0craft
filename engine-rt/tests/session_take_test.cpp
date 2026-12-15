#include "session/session_take.hpp"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace f0craft;
using session::HarpFrame;

HarpFrame frame(std::uint64_t s, int hole, dsp::Breath b, int bend, int reed_midi, float cents) {
    HarpFrame f{};
    f.sample = s;
    f.pitched = f.resolved = true;
    f.hole = std::int8_t(hole), f.bend = std::int8_t(bend), f.breath = b;
    f.midi_float = float(reed_midi) + cents / 100.0f;
    f.cents = cents;
    f.freq_hz = 440.0f * std::exp2((f.midi_float - 69.0f) / 12.0f);
    f.confidence = 0.9f;
    return f;
}

int main() {
    const std::uint32_t hop = 256, sr = 48000;
    std::vector<HarpFrame> fr;
    std::uint64_t s = 100'000;
    // -4 for 40 frames, +8 c sharp
    for (int i = 0; i < 40; ++i, s += hop) fr.push_back(frame(s, 4, dsp::Breath::Draw, 0, 74, 8));
    s += 20 * hop;  // gap
    // -3 bending down to -3'' and holding: 8 frames natural, 6 frames passing -3', 30 frames on -3''
    for (int i = 0; i < 8; ++i, s += hop) fr.push_back(frame(s, 3, dsp::Breath::Draw, 0, 71, -10));
    for (int i = 0; i < 6; ++i, s += hop) fr.push_back(frame(s, 3, dsp::Breath::Draw, -1, 70, -20));
    for (int i = 0; i < 30; ++i, s += hop) fr.push_back(frame(s, 3, dsp::Breath::Draw, -2, 69, -15));
    // a 5-frame blip: too short to be a note
    s += 10 * hop;
    for (int i = 0; i < 5; ++i, s += hop) fr.push_back(frame(s, 6, dsp::Breath::Blow, 0, 79, 0));

    // Song starts at sample 100'000 + 48'000 (1 s in), compensated by a 1728-sample round trip, loop from 10 s.
    const session::Timeline tl{.sample_rate = sr, .origin = 100'000 - 48'000 + 1728, .loop_start = 10.0};
    const auto t = session::harmonica_take(fr, tl, "C", hop, 10);
    assert(t.notes.size() == 2);
    const auto& a = t.notes[0];
    assert(a.pitch_midi == 74 && std::abs(a.cents_offset - 8) < 1e-6 && a.instrument_meta->hole == 4);
    assert(*a.instrument_meta->breath == "draw" && *a.instrument_meta->bend_semitones == 0);
    assert(std::abs(a.start_sec - (10.0 + (48'000 - 1728) / 48000.0)) < 1e-9);
    assert(std::abs(a.duration_sec - 40.0 * hop / sr) < 1e-9);
    const auto& b = t.notes[1];
    assert(b.pitch_midi == 69 && *b.instrument_meta->bend_semitones == -2 && std::abs(b.cents_offset + 15) < 1e-6);
    assert(b.pitch_contour && b.pitch_contour->size() == 11);  // 44 frames, every 4th
    assert(t.notes[0].note_id == "n_0001" && t.notes[1].note_id == "n_0002");

    // MIDI: one note in the count-in (dropped), one after the start.
    std::vector<audio::MidiEvent> ev = {{1000, 0x90, 60, 100}, {2000, 0x80, 60, 0},
                                        {60'000, 0x90, 64, 90}, {72'000, 0x90, 64, 0}};
    const session::Timeline mt{.sample_rate = sr, .origin = 48'000, .loop_start = 2.0};
    const auto m = session::midi_take(ev, 80'000, mt);
    assert(m.notes.size() == 1 && m.notes[0].pitch_midi == 64 && m.notes[0].velocity == 90);
    assert(std::abs(m.notes[0].start_sec - 2.25) < 1e-9 && std::abs(m.notes[0].duration_sec - 0.25) < 1e-9);
    // Any instrument: G3 with vibrato (±40 c), A3 plucked twice (a 9 dB re-attack), a slide up to B3.
    std::vector<HarpFrame> g;
    auto pf = [&](std::uint64_t at, float midi, float db) {
        HarpFrame f{};
        f.sample = at, f.pitched = true, f.midi_float = midi, f.rms_db = db, f.confidence = 0.9f;
        f.freq_hz = 440.0f * std::exp2((midi - 69.0f) / 12.0f);
        return f;
    };
    s = 0;
    for (int i = 0; i < 30; ++i, s += hop) g.push_back(pf(s, 55.0f + 0.4f * float(std::sin(i * 0.8)), -20));
    for (int i = 0; i < 20; ++i, s += hop) g.push_back(pf(s, 57.05f, -20 - 0.5f * float(i)));  // decaying
    for (int i = 0; i < 20; ++i, s += hop) g.push_back(pf(s, 57.05f, -21));                    // plucked again
    for (int i = 0; i < 4; ++i, s += hop) g.push_back(pf(s, 57.5f + 0.4f * float(i), -21));     // slide
    for (int i = 0; i < 20; ++i, s += hop) g.push_back(pf(s, 58.9f, -21));
    const auto p = session::pitched_take(g, {.sample_rate = sr, .origin = 0, .loop_start = 0}, "guitar_standard", hop, 10);
    assert(p.notes.size() == 4);
    assert(p.notes[0].pitch_midi == 55 && p.notes[1].pitch_midi == 57 && p.notes[2].pitch_midi == 57);
    assert(p.notes[3].pitch_midi == 59 && std::abs(p.notes[3].cents_offset + 10) < 1);
    assert(std::abs(p.notes[2].start_sec - 50.0 * hop / sr) < 1e-9);
    assert(p.notes[0].instrument_meta->instrument == "guitar_standard" && !p.notes[0].instrument_meta->hole);
    {   // Singing: a scoop up to G3, the same pitch on a second syllable, a wobble, then a slide to A3.
        std::vector<HarpFrame> v;
        dsp::BandLevels open, shut;
        open.fill(-30), shut.fill(-55);
        auto sing = [&](int n, float from, float to, float conf, const dsp::BandLevels& b) {
            for (int i = 0; i < n; ++i) {
                HarpFrame f{};
                f.sample = v.size() * hop, f.rms_db = -20, f.confidence = conf, f.bands_db = b;
                f.pitched = conf > 0.9f, f.midi_float = f.pitched ? from + (to - from) * float(i) / float(n) : 0;
                v.push_back(f);
            }
        };
        sing(40, 0, 0, 0.2f, shut);
        sing(25, 53.6f, 54.2f, 0.99f, open);  // the scoop: 0.13 s around F#3
        sing(90, 55, 55.1f, 0.99f, open);
        sing(5, 55, 55, 0.95f, shut);         // "row, row"
        sing(60, 55, 55.1f, 0.99f, open);
        sing(8, 56, 56, 0.99f, open);         // a wobble is no note
        sing(60, 55, 55.1f, 0.99f, open);
        sing(12, 55.2f, 56.8f, 0.99f, open);  // nor is a slide
        sing(80, 57, 57, 0.99f, open);
        sing(40, 0, 0, 0.2f, shut);
        const session::Timeline tl{.sample_rate = sr, .origin = 0, .loop_start = 0};
        const auto t = session::sung_take(v, tl, "voice", hop);
        assert(t.notes.size() == 3);
        assert(t.notes[0].pitch_midi == 55 && t.notes[1].pitch_midi == 55 && t.notes[2].pitch_midi == 57);
        auto near = [&](double sec, int f) { return std::abs(sec - double(f) * hop / sr) < 0.05; };
        assert(near(t.notes[0].start_sec, 40) && near(t.notes[1].start_sec, 157) && near(t.notes[2].start_sec, 294));
        assert(session::sung_take({}, tl, "voice", hop).notes.empty());
        assert(session::sung_take(std::span(v).first(45), tl, "voice", hop).notes.empty());
    }
    {   // Chords: one from the count-in into the song, then a change; at half speed.
        std::vector<dsp::ChordFrame> fr;
        for (std::uint64_t k = 0; k < 94; ++k) {  // 4 s
            dsp::ChordFrame f{.sample_index = (k + 1) * 2048, .rms_db = -20, .p = {}};
            f.p[k < 47 ? 0 : 12 + 9] = 0.9f, f.p[7] = 0.1f;
            fr.push_back(f);
        }
        auto t = session::chord_take(fr, {.sample_rate = 48000, .origin = 48000, .loop_start = 10.0});
        assert(t.notes.empty() && t.chords.size() == 2 && t.role == "user_take");
        const auto &c = t.chords[0], &am = t.chords[1];
        assert(c.symbol == "C" && c.quality == "maj" && c.start_sec == 10.0 && std::abs(c.end_sec - 11.03) < 0.05);
        assert(am.symbol == "Am" && am.root == "A" && am.quality == "min" && am.alternatives[0].symbol == "G");
        assert(std::abs(am.confidence - 0.9) < 0.01);
        session::to_song_time(t, 0.5);
        assert(t.chords[0].start_sec == 5.0);
    }
    std::puts("session_take_test ok");
}
