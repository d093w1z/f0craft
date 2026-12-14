#include "dsp/richter.hpp"

#include <cassert>
#include <cmath>
#include <cstdio>

using namespace f0craft::dsp;

int main() {
    RichterHarmonica c("C");
    // 20 natural reeds + bends: 1D(1) 2D(2) 3D(3) 4D(1) 6D(1) 8B(1) 9B(1) 10B(2) = 32.
    assert(c.size() == 32);
    assert(c.midi_of(1, Breath::Blow, 0) == 60 && c.midi_of(10, Breath::Draw, 0) == 93);
    assert(c.midi_of(2, Breath::Draw, -1) == 66 && c.midi_of(2, Breath::Draw, -2) == 65);
    assert(c.midi_of(3, Breath::Draw, -3) == 68 && !c.midi_of(3, Breath::Draw, -4));
    assert(c.midi_of(10, Breath::Blow, -2) == 94 && !c.midi_of(5, Breath::Draw, -1) && !c.midi_of(3, Breath::Blow, -1));
    assert(c.can_bend_down(2, Breath::Draw) && !c.can_bend_down(3, Breath::Blow) && c.can_bend_down(8, Breath::Blow));

    // Unambiguous bend pitch, cents relative to the bent pitch.
    auto r = c.resolve(65.0 - 0.12);  // F4 -12 cents: only 2 draw -2 makes it
    assert(r && r->pos.hole == 2 && r->pos.breath == Breath::Draw && r->pos.bend == -2 && !r->ambiguous);
    assert(std::abs(r->cents_offset + 12.0) < 1e-9);

    // G4 = 2 draw = 3 blow.
    r = c.resolve(67.0);
    assert(r && r->ambiguous && r->pos.bend == 0);
    r = c.resolve(67.0, {.expected = ReedPosition{3, Breath::Blow, 0, 67}});
    assert(r->pos.hole == 3 && r->pos.breath == Breath::Blow);
    r = c.resolve(67.0, {.prev_hole = 4});  // coming from hole 4: 3 blow is adjacent
    assert(r->pos.hole == 3);
    r = c.resolve(67.0, {.prev_hole = 1});
    assert(r->pos.hole == 2 && r->pos.breath == Breath::Draw);
    // Bending down from G4 can only be 2 draw (3 blow cannot bend down), even next to hole 3/4.
    r = c.resolve(66.8, {.prev_hole = 4, .bending_down = true});
    assert(r->pos.hole == 2 && r->pos.breath == Breath::Draw && r->pos.bend == 0);

    // Missing note on a C harp (Eb4 needs an overblow).
    assert(!c.resolve(63.0));

    // Other keys transpose; G harp sits a fourth below C.
    RichterHarmonica g("G");
    assert(g.midi_of(1, Breath::Blow, 0) == 55 && g.midi_of(3, Breath::Draw, -1) == 65);
    std::puts("richter_test: ok");
}
