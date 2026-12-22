// Overblows, overdraws and the 12-hole chromatic: every note, there and back, in all twelve keys.
#include <cassert>
#include <set>
#include <string>

#include "dsp/richter.hpp"

using namespace f0craft::dsp;

int main() {
    const char* keys[] = {"C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};
    for (const char* k : keys) {
        RichterHarmonica plain(k), over(k, true);
        // The old layout gives what it gave: no overblows, 32 positions.
        assert(plain.size() == 32);
        for (std::size_t i = 0; i < plain.size(); ++i) assert(plain[i].bend <= 0);
        // Overblows add eight notes; the others stay as they were.
        assert(over.size() == 40);
        int ups = 0;
        for (std::size_t i = 0; i < over.size(); ++i) {
            const auto& p = over[i];
            assert(over.midi_of(p.hole, p.breath, p.bend) == p.midi);  // there
            auto r = over.resolve(p.midi);                              // and back
            assert(r && r->pos.midi == p.midi);
            if (p.bend > 0) {
                ++ups;
                assert(p.hole != 2 && p.hole != 3);
                assert(!plain.midi_of(p.hole, p.breath, p.bend));
            } else {
                assert(plain.midi_of(p.hole, p.breath, p.bend) == p.midi);
            }
        }
        assert(ups == 8);
        const int off = over.key_offset();
        assert(over.midi_of(4, Breath::Blow, 1) == 75 + off);   // hole 4 overblow
        assert(over.midi_of(1, Breath::Blow, 1) == 63 + off);
        assert(over.midi_of(6, Breath::Blow, 1) == 82 + off);
        assert(over.midi_of(7, Breath::Draw, 1) == 85 + off);   // hole 7 overdraw
        assert(over.midi_of(10, Breath::Draw, 1) == 97 + off);
        assert(!over.midi_of(2, Breath::Blow, 1) && !over.midi_of(4, Breath::Draw, 1));

        ChromaticHarmonica ch(k);
        std::set<int> notes;
        for (std::size_t i = 0; i < ch.size(); ++i) {
            const auto& p = ch[i];
            assert(ch.midi_of(p.hole, p.breath, p.slide) == p.midi);
            auto r = ch.resolve(p.midi);
            assert(r && r->midi == p.midi);
            assert(ch.midi_of(r->hole, r->breath, r->slide) == p.midi);
            notes.insert(p.midi);
        }
        assert(!ch.resolve(40) && !ch.resolve(100 + off));
        // Slide in is a semitone above slide out.
        for (int h = 1; h <= 12; ++h)
            for (auto b : {Breath::Blow, Breath::Draw}) assert(*ch.midi_of(h, b, true) == *ch.midi_of(h, b, false) + 1);
        assert(ch.midi_of(1, Breath::Blow, false) == 60 + off && ch.midi_of(12, Breath::Draw, true) == 96 + off);
        // Every semitone from the lowest to the highest note is playable.
        for (int m = *notes.begin(); m <= *notes.rbegin(); ++m) assert(ch.resolve(m));
    }
    return 0;
}
