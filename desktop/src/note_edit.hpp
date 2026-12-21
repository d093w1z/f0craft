// What the roll does to notes, in seconds and without a window: quantize, legato, and the clipboard.
#pragma once

#include "schema/umds.hpp"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace f0craft::desk {

struct Quantize {
    enum Edge { starts, ends, both };
    Edge edge = starts;
    double strength = 1;  // 0 leaves a note where it is, 1 puts it on the grid
    double swing = .5;    // where the second of each pair of grid points falls: .5 straight, .667 as triplets
    std::string grid = "1/16";
};
Quantize& last_quantize();  // the settings of the last time, kept

// Seconds of one step of a grid ("1/4", "1/8", "1/16", "1/8T", "1/16T") at `beat_sec` per quarter note.
double grid_seconds(const std::string& grid, double beat_sec);
// The grid point nearest to `t`; every second point is late by `swing`.
double on_grid(double t, double step, double swing);
void quantize(umds::Note& n, double step, const Quantize& q);
void nudge(umds::Note& n, double by_sec);
// Each note ends where the next begins; the last one stays as it is.
void make_legato(const std::vector<umds::Note*>& notes);

// Notes as copied: starts counted from the first one, every other detail as it was.
struct NoteBoard { std::vector<umds::Note> notes; };
NoteBoard& note_board();
void copy_notes(NoteBoard& to, const std::vector<umds::Note>& from);
// The copies for `at`, each with an id from `new_id`.
std::vector<umds::Note> paste_notes(const NoteBoard& b, double at, const std::function<std::string()>& new_id);

// Velocities by hand. A stroke from (t0, v0) to (t1, v1) sets every note starting between, along the line.
std::map<std::string, int> velocity_stroke(const std::vector<std::shared_ptr<const umds::Note>>& notes, double t0, int v0, double t1, int v1);
// A group moved so that `lead` has `to`: every note with a velocity moves by the same amount; notes without one stay without.
std::map<std::string, int> velocity_group(const std::vector<std::shared_ptr<const umds::Note>>& group, const std::string& lead, int to);

}  // namespace f0craft::desk
