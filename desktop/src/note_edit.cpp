#include "note_edit.hpp"

#include <algorithm>
#include <cmath>

namespace f0craft::desk {

Quantize& last_quantize() {
    static Quantize q;
    return q;
}

double grid_seconds(const std::string& grid, double beat_sec) {
    if (grid == "1/4") return beat_sec;
    if (grid == "1/8") return beat_sec / 2;
    if (grid == "1/8T") return beat_sec / 3;
    if (grid == "1/16T") return beat_sec / 6;
    return beat_sec / 4;
}

double on_grid(double t, double step, double swing) {
    if (step <= 0) return t;
    const double late = std::clamp(swing - .5, 0.0, .5) * 2 * step;
    const auto at = [&](long i) { return double(i) * step + (i % 2 != 0 ? late : 0); };
    const long c = std::lround(t / step);
    double best = at(c);
    for (long i = c - 1; i <= c + 1; ++i) if (std::abs(at(i) - t) < std::abs(best - t)) best = at(i);
    return std::max(0.0, best);
}

void quantize(umds::Note& n, double step, const Quantize& q) {
    const double s = n.start_sec, e = n.start_sec + n.duration_sec;
    const double ns = q.edge == Quantize::ends ? s : s + q.strength * (on_grid(s, step, q.swing) - s);
    double ne = q.edge == Quantize::starts ? e + (ns - s) : e + q.strength * (on_grid(e, step, q.swing) - e);
    ne = std::max(ne, ns + .01);
    n.start_sec = ns, n.duration_sec = ne - ns;
}

void nudge(umds::Note& n, double by_sec) { n.start_sec = std::max(0.0, n.start_sec + by_sec); }

void make_legato(const std::vector<umds::Note*>& notes) {
    auto v = notes;
    std::stable_sort(v.begin(), v.end(), [](auto* a, auto* b) { return a->start_sec < b->start_sec; });
    for (std::size_t i = 0; i + 1 < v.size(); ++i) {
        std::size_t j = i + 1;
        while (j < v.size() && v[j]->start_sec <= v[i]->start_sec + .001) ++j;  // notes of one chord end together
        if (j < v.size()) v[i]->duration_sec = v[j]->start_sec - v[i]->start_sec;
    }
}

NoteBoard& note_board() {
    static NoteBoard b;
    return b;
}

void copy_notes(NoteBoard& to, const std::vector<umds::Note>& from) {
    if (from.empty()) return;
    double first = from[0].start_sec;
    for (const auto& n : from) first = std::min(first, n.start_sec);
    to.notes = from;
    for (auto& n : to.notes) n.start_sec -= first;
}

std::vector<umds::Note> paste_notes(const NoteBoard& b, double at, const std::function<std::string()>& new_id) {
    auto v = b.notes;
    for (auto& n : v) n.note_id = new_id(), n.start_sec += std::max(0.0, at);
    return v;
}

}  // namespace f0craft::desk
