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

std::map<std::string, int> velocity_stroke(const std::vector<std::shared_ptr<const umds::Note>>& notes, double t0, int v0, double t1, int v1) {
    if (t1 < t0) std::swap(t0, t1), std::swap(v0, v1);
    std::map<std::string, int> out;
    for (const auto& n : notes) {
        if (n->start_sec < t0 || n->start_sec > t1) continue;
        const double f = t1 > t0 ? (n->start_sec - t0) / (t1 - t0) : 1;
        out[n->note_id] = std::clamp(int(std::lround(v0 + (v1 - v0) * f)), 1, 127);
    }
    return out;
}
std::map<std::string, int> velocity_group(const std::vector<std::shared_ptr<const umds::Note>>& group, const std::string& lead, int to) {
    std::map<std::string, int> out;
    int base = 90, low = 127, high = 1;
    for (const auto& n : group) {
        if (n->note_id == lead) base = n->velocity.value_or(90);
        if (n->velocity) low = std::min(low, *n->velocity), high = std::max(high, *n->velocity);
    }
    const int by = std::clamp(to - base, 1 - low, 127 - high);  // all stay inside 1..127, so the differences stay
    for (const auto& n : group) {
        if (n->note_id == lead) out[n->note_id] = std::clamp(base + by, 1, 127);
        else if (n->velocity) out[n->note_id] = *n->velocity + by;
    }
    return out;
}

}  // namespace f0craft::desk
