#include "scoring/scorer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <tuple>
#include <vector>

namespace f0craft::scoring {
namespace {

using nlohmann::json;
using umds::Chord;
using umds::Note;
using umds::Track;
using Pairs = std::map<int, int>;         // index in the reference -> index in the take
using Line = std::pair<double, double>;   // take time = first * reference time + second
using Values = std::vector<double>;

constexpr double kInf = std::numeric_limits<double>::infinity();

json maybe(const std::optional<double>& v) { return v ? json(*v) : json(nullptr); }

double mean(const Values& v) {
    double s = 0;
    for (double x : v) s += x;
    return v.empty() ? 0.0 : s / double(v.size());
}

double median(Values v) {
    const auto mid = v.begin() + std::ptrdiff_t(v.size() / 2);
    std::nth_element(v.begin(), mid, v.end());
    if (v.size() % 2) return *mid;
    return (*std::max_element(v.begin(), mid) + *mid) / 2;
}

std::optional<double> rms(const Values& v) {
    if (v.empty()) return {};
    double s = 0;
    for (double x : v) s += x * x;
    return std::sqrt(s / double(v.size()));
}

json stats(const Values& v) {
    if (v.empty()) return {{"mean", nullptr}, {"std", nullptr}, {"mean_abs", nullptr}, {"max_abs", nullptr}};
    const double m = mean(v);
    double var = 0, abs = 0, top = 0;
    for (double x : v) var += (x - m) * (x - m), abs += std::abs(x), top = std::max(top, std::abs(x));
    const double n = double(v.size());
    return {{"mean", m}, {"std", std::sqrt(var / n)}, {"mean_abs", abs / n}, {"max_abs", top}};
}

json about(const Track& t) {
    return {{"track_id", t.track_id}, {"provenance", t.provenance}, {"algorithm", t.algorithm ? json(*t.algorithm) : json(nullptr)}};
}

json loop_json(const Options& o) { return o.loop ? json{o.loop->first, o.loop->second} : json(nullptr); }

void check(const Options& o) {
    if (o.loop && !(o.loop->second > o.loop->first)) throw std::invalid_argument("the loop ends before it starts");
    if (o.end_sec && !std::isfinite(*o.end_sec)) throw std::invalid_argument("end_sec is not a time");
}

int passes(const std::pair<double, double>& loop, double end) {
    return std::max(1, int(std::ceil((end - loop.first) / (loop.second - loop.first))));
}

template <class T> std::vector<T> by_start(std::vector<T> v) {
    std::stable_sort(v.begin(), v.end(), [](const T& a, const T& b) { return a.start_sec < b.start_sec; });
    return v;
}

std::vector<Note> expand(const Track& ref, const Options& o, double take_end) {
    std::vector<Note> out;
    const auto notes = by_start(ref.notes);
    if (!o.loop) {
        for (const auto& n : notes)
            if (n.start_sec < take_end) out.push_back(n);
        return out;
    }
    const auto [ls, le] = *o.loop;
    for (int k = 0; k < passes(*o.loop, take_end); ++k)
        for (const auto& n : notes) {
            const double at = n.start_sec + k * (le - ls);
            if (n.start_sec < ls || n.start_sec >= le || at >= take_end) continue;
            out.push_back(n);
            out.back().note_id += "#" + std::to_string(k + 1);
            out.back().start_sec = at;
        }
    return out;
}

Pairs match(const std::vector<Note>& ref, const std::vector<Note>& take, double tol_s) {
    std::map<int, std::vector<int>> by_pitch;
    for (int j = 0; j < int(take.size()); ++j) by_pitch[take[j].pitch_midi].push_back(j);
    std::vector<std::tuple<double, int, int>> near;
    for (int i = 0; i < int(ref.size()); ++i)
        for (int j : by_pitch[ref[i].pitch_midi])
            if (const double dt = std::abs(take[j].start_sec - ref[i].start_sec); dt <= tol_s) near.emplace_back(dt, i, j);
    std::sort(near.begin(), near.end());
    Pairs pairs;
    std::vector<bool> used(take.size());
    for (const auto& [dt, i, j] : near)
        if (!used[j] && pairs.emplace(i, j).second) used[j] = true;
    return pairs;
}

Pairs align_once(const std::vector<Note>& ref, const std::vector<Note>& take, const std::optional<Line>& line) {
    const int n = int(ref.size()), m = int(take.size());
    const std::size_t w = std::size_t(m) + 1;
    std::vector<double> cost((std::size_t(n) + 1) * w), pair(std::size_t(n) * w);
    const auto at = [w](auto& v, int i, int j) -> double& { return v[std::size_t(i) * w + std::size_t(j)]; };
    for (int i = 0; i <= n; ++i) at(cost, i, 0) = i;
    for (int j = 0; j <= m; ++j) at(cost, 0, j) = j;
    for (int i = 1; i <= n; ++i)
        for (int j = 1; j <= m; ++j) {
            double& p = at(pair, i - 1, j - 1);
            p = ref[i - 1].pitch_midi == take[j - 1].pitch_midi ? 0.0 : 2.0;
            if (line) {
                const double due = line->first * ref[i - 1].start_sec + line->second;
                p += std::min(std::abs(take[j - 1].start_sec - due), 1.0) / (std::min(n, m) + 1);
            }
            at(cost, i, j) = std::min({at(cost, i - 1, j - 1) + p, at(cost, i - 1, j) + 1, at(cost, i, j - 1) + 1});
        }
    Pairs pairs;
    for (int i = n, j = m; i && j;) {
        if (at(cost, i, j) == at(cost, i - 1, j - 1) + at(pair, i - 1, j - 1)) {
            if (ref[i - 1].pitch_midi == take[j - 1].pitch_midi) pairs[i - 1] = j - 1;
            --i, --j;
        } else if (at(cost, i, j) == at(cost, i - 1, j) + 1) {
            --i;
        } else {
            --j;
        }
    }
    return pairs;
}

// Reference and take times of the pairs.
std::pair<Values, Values> times(const Pairs& pairs, const std::vector<Note>& ref, const std::vector<Note>& take) {
    Values x, y;
    for (const auto& [i, j] : pairs) x.push_back(ref[i].start_sec), y.push_back(take[j].start_sec);
    return {x, y};
}

Line robust_line(const Values& x, const Values& y) {
    Values slopes, rest;
    for (std::size_t i = 0; i < x.size(); ++i)
        for (std::size_t j = i + 1; j < x.size(); ++j)
            if (x[j] != x[i]) slopes.push_back((y[j] - y[i]) / (x[j] - x[i]));
    const double a = slopes.empty() ? 1.0 : median(std::move(slopes));
    for (std::size_t i = 0; i < x.size(); ++i) rest.push_back(y[i] - a * x[i]);
    return {a, median(std::move(rest))};
}

// Least squares; x must not be all the same.
Line fit_line(const Values& x, const Values& y) {
    const double mx = mean(x), my = mean(y);
    double xy = 0, xx = 0;
    for (std::size_t i = 0; i < x.size(); ++i) xy += (x[i] - mx) * (y[i] - my), xx += (x[i] - mx) * (x[i] - mx);
    return {xy / xx, my - xy / xx * mx};
}

Pairs align(const std::vector<Note>& ref, const std::vector<Note>& take) {
    const Pairs late = align_once(ref, take, {});
    if (late.size() < 3) return late;
    Pairs early;
    for (const auto& [i, j] : align_once({ref.rbegin(), ref.rend()}, {take.rbegin(), take.rend()}, {}))
        early[int(ref.size()) - 1 - i] = int(take.size()) - 1 - j;
    Pairs best = late;
    double least = kInf;
    for (Pairs pairs : {late, early})
        for (int round = 0; round < 3; ++round) {
            const auto [x, y] = times(pairs, ref, take);
            const Line line = robust_line(x, y);
            if (line.first <= 0) break;
            double off = 0;
            for (std::size_t i = 0; i < x.size(); ++i) off += std::min(std::abs(y[i] - line.first * x[i] - line.second), 1.0);
            if (off < least) best = pairs, least = off;
            Pairs again = align_once(ref, take, line);
            if (again == pairs) break;
            pairs = std::move(again);
        }
    return best;
}

// --- Chords ---

struct Triad {
    int root;
    std::string kind;
    bool operator==(const Triad&) const = default;
};

Triad triad(const Chord& c) {
    static const std::map<char, int> pcs{{'C', 0}, {'D', 2}, {'E', 4}, {'F', 5}, {'G', 7}, {'A', 9}, {'B', 11}};
    if (c.root.empty() || !pcs.count(c.root[0])) throw std::invalid_argument("unknown chord root " + c.root);
    const std::string sign = c.root.substr(1);
    const int root = (pcs.at(c.root[0]) + (sign == "#" ? 1 : sign == "b" ? 11 : 0)) % 12;
    const std::string& q = c.quality;
    for (const char* k : {"dim", "min7b5", "half-dim"})
        if (q.starts_with(k)) return {root, "dim"};
    if (q.starts_with("m") && !q.starts_with("maj")) return {root, "min"};
    for (const char* k : {"aug", "sus2", "sus4"})
        if (q.find(k) != std::string::npos) return {root, k};
    return {root, q == "5" ? "5" : "maj"};
}

std::set<int> tones(const Triad& t) {
    static const std::map<std::string, std::vector<int>> shapes{{"maj", {0, 4, 7}},  {"min", {0, 3, 7}},  {"dim", {0, 3, 6}}, {"aug", {0, 4, 8}},
                                                                {"sus2", {0, 2, 7}}, {"sus4", {0, 5, 7}}, {"5", {0, 7}}};
    std::set<int> out;
    for (int k : shapes.at(t.kind)) out.insert((t.root + k) % 12);
    return out;
}

bool same_triad(const Chord& ref, const Chord& take) {
    const Triad r = triad(ref), t = triad(take);
    if (r.kind == "5") return r.root == t.root && (t.kind == "5" || t.kind == "maj" || t.kind == "min");
    return tones(r) == tones(t);
}

struct Due {
    std::string id;
    const Chord* chord;
    double start, end;
};

std::vector<Due> expected(const std::vector<Chord>& ref, const Options& o, double end) {
    std::vector<Due> out;
    const auto add = [&](const std::string& id, const Chord& c, double a, double b) {
        if (b - a > 0.1) out.push_back({id, &c, a, b});  // not one cut off by Stop
    };
    if (!o.loop) {
        for (const auto& c : ref)
            if (c.start_sec < end) add(c.chord_id, c, c.start_sec, std::min(c.end_sec, end));
        return out;
    }
    const auto [ls, le] = *o.loop;
    for (int k = 0; k < passes(*o.loop, end); ++k)
        for (const auto& c : ref) {
            const double shift = k * (le - ls);
            add(c.chord_id + "#" + std::to_string(k + 1), c, std::max(c.start_sec, ls) + shift, std::min(std::min(c.end_sec, le) + shift, end));
        }
    return out;
}

}  // namespace

json score(const Track& ref, const Track& take, const Options& o) {
    check(o);
    const bool self_paced = o.mode == "dtw_practice", audio = o.instrument != "midi";
    if ((!self_paced && o.mode != "jam_sync") || (audio && o.instrument != "audio" && o.instrument != "harmonica"))
        throw std::invalid_argument("unknown mode " + o.mode + " or instrument " + o.instrument);
    const double tol = o.tolerance_ms.value_or(0) > 0 ? *o.tolerance_ms : audio ? 120.0 : 75.0;
    const auto played = by_start(take.notes);
    double take_end = 0;
    for (const auto& n : played) take_end = std::max(take_end, n.start_sec + n.duration_sec);
    take_end = o.end_sec.value_or(take_end + tol / 1000);
    Options timeline = o;
    if (self_paced) timeline.loop.reset(), take_end = kInf, timeline.start_sec = 0;
    auto due = expand(ref, timeline, take_end);
    due.erase(std::remove_if(due.begin(), due.end(), [&](const Note& n) { return n.start_sec < timeline.start_sec; }), due.end());

    std::optional<double> tempo_ratio;
    Pairs pairs;
    std::map<int, double> timing;
    if (!self_paced) {
        pairs = match(due, played, tol / 1000);
        for (const auto& [i, j] : pairs) timing[i] = (played[j].start_sec - due[i].start_sec) * 1000;
    } else {
        pairs = align(due, played);
        if (pairs.size() >= 2) {
            const auto [x, y] = times(pairs, due, played);
            Line line{1.0, mean(y) - mean(x)};  // all at one moment, as in a single chord: no tempo to tell
            if (x.front() != x.back() && y.front() != y.back()) line = fit_line(x, y), tempo_ratio = 1 / line.first;
            for (const auto& [i, j] : pairs) timing[i] = (played[j].start_sec - (line.first * due[i].start_sec + line.second)) / line.first * 1000;
        } else {
            for (const auto& [i, j] : pairs) timing[i] = 0.0;
        }
    }

    const bool with_velocity = ref.provenance == "live_capture" || ref.provenance == "human_verified";
    json notes = json::array(), extra = json::array();
    Values timings, steady, bent, t_scores, i_scores, v_scores;
    std::vector<bool> used(played.size());
    for (int i = 0; i < int(due.size()); ++i) {
        const Note& r = due[i];
        json e = {{"ref_note_id", r.note_id}, {"pitch_midi", r.pitch_midi}, {"ref_start_sec", r.start_sec}};
        const auto it = pairs.find(i);
        e["status"] = it == pairs.end() ? "missed" : "matched";
        if (it != pairs.end()) {
            const Note& t = played[it->second];
            used[it->second] = true;
            const double dt = timing[i];
            timings.push_back(dt);
            t_scores.push_back(std::max(0.0, 1 - std::abs(dt) / tol));
            e["take_note_id"] = t.note_id, e["timing_offset_ms"] = dt, e["take_confidence"] = t.confidence;
            if (audio) {
                const auto bends = [](const Note& n) { return n.instrument_meta && n.instrument_meta->bend_semitones.value_or(0) != 0; };
                const bool b = bends(r) || bends(t);
                (b ? bent : steady).push_back(t.cents_offset);
                i_scores.push_back(std::clamp(2 - std::abs(t.cents_offset) / (b ? 30.0 : 25.0), 0.0, 1.0));
                e["cents_error"] = t.cents_offset, e["bent"] = b;
            }
            if (with_velocity && r.velocity && t.velocity) {
                v_scores.push_back(std::max(0.0, 1 - std::abs(*t.velocity - *r.velocity) / 64.0));
                e["velocity_error"] = *t.velocity - *r.velocity;
            }
        }
        notes.push_back(std::move(e));
    }
    for (std::size_t j = 0; j < played.size(); ++j)
        if (!used[j])
            extra.push_back({{"take_note_id", played[j].note_id}, {"pitch_midi", played[j].pitch_midi}, {"start_sec", played[j].start_sec}});

    const double m = double(pairs.size()), nr = double(due.size()), nt = double(played.size());
    const double precision = nt ? m / nt : 0.0, recall = nr ? m / nr : 0.0;
    const double f1 = m ? 2 * precision * recall / (precision + recall) : 0.0;
    const double on_time = mean(t_scores);
    json intonation;
    double composite = 0;
    if (audio) {
        const auto s = rms(steady), b = rms(bent);
        const double in_tune = mean(i_scores);
        intonation = {{"steady_rms_cents", maybe(s)}, {"bent_rms_cents", maybe(b)}, {"steady_pass", s.value_or(0) <= 25.0},
                      {"bent_pass", b.value_or(0) <= 30.0}, {"score", in_tune}};
        composite = 100 * (0.4 * f1 + 0.3 * on_time + 0.3 * in_tune);
    } else {
        composite = 100 * (0.5 * f1 + 0.5 * (v_scores.empty() ? on_time : 0.5 * on_time + 0.5 * mean(v_scores)));
    }
    return {{"mode", o.mode}, {"instrument", o.instrument}, {"tolerance_ms", tol}, {"loop", loop_json(timeline)},
            {"reference", about(ref)}, {"take", about(take)},
            {"summary",
             {{"reference_notes", due.size()}, {"take_notes", played.size()}, {"matched", pairs.size()}, {"missed", due.size() - pairs.size()},
              {"extra", extra.size()}, {"precision", precision}, {"recall", recall}, {"note_accuracy", f1}, {"timing_ms", stats(timings)},
              {"timing_score", on_time}, {"tempo_ratio", maybe(tempo_ratio)}, {"velocity_scored", !v_scores.empty()},
              {"intonation", intonation}, {"composite_score", composite}}},
            {"notes", notes}, {"extra_notes", extra}};
}

json score_chords(const Track& ref, const Track& take, const Options& o) {
    check(o);
    if (ref.chords.empty()) throw std::invalid_argument("this song has no chords to compare with: add them in the chord lane");
    const double tol = o.tolerance_ms.value_or(0) > 0 ? *o.tolerance_ms : 250.0;
    const auto song = by_start(ref.chords), played = by_start(take.chords);
    double end = 0;
    for (const auto& c : played) end = std::max(end, c.end_sec);
    end = o.end_sec.value_or(end);

    json notes = json::array(), extra = json::array();
    Values timings;
    double right = 0, total = 0;
    int exact = 0, matched = 0;
    std::vector<bool> used(played.size());
    const Chord* before = nullptr;
    for (const auto& [id, c, a, b] : expected(song, o, end)) {
        double good = 0, most = 0, best_overlap = 0, nearest = kInf;
        const Chord *longest = nullptr, *best = nullptr, *first = nullptr;
        for (std::size_t j = 0; j < played.size(); ++j) {
            const Chord& t = played[j];
            const double overlap = std::min(b, t.end_sec) - std::max(a, t.start_sec);
            if (overlap <= 0) continue;
            if (overlap > most) most = overlap, longest = &t;
            if (!same_triad(*c, t)) continue;
            good += overlap;
            used[j] = true;
            if (overlap > best_overlap) best_overlap = overlap, best = &t;
            if (std::abs(t.start_sec - a) < nearest) nearest = std::abs(t.start_sec - a), first = &t;
        }
        const double share = std::min(1.0, good / (b - a));
        right += good;
        total += b - a;
        json e = {{"ref_note_id", id}, {"symbol", c->symbol}, {"ref_start_sec", a}, {"ref_end_sec", b}, {"share", share}};
        if (longest) e["heard"] = longest->symbol;
        const bool hit = share >= 0.5;
        e["status"] = hit ? "matched" : "missed";
        if (hit) {
            ++matched;
            const bool same = triad(*c).root == triad(*best).root && c->quality == best->quality;
            exact += same;
            e["take_note_id"] = best->chord_id, e["take_confidence"] = best->confidence, e["exact"] = same;
            if (!(before && same_triad(*before, *c)) && first->start_sec > (o.loop ? o.loop->first : 0.0) + 1e-6) {
                timings.push_back((first->start_sec - a) * 1000);
                e["timing_offset_ms"] = timings.back();
            }
        }
        notes.push_back(std::move(e));
        before = c;
    }
    for (std::size_t j = 0; j < played.size(); ++j)
        if (!used[j] && played[j].start_sec < end)
            extra.push_back({{"take_note_id", played[j].chord_id}, {"symbol", played[j].symbol}, {"start_sec", played[j].start_sec}});

    const int nr = int(notes.size()), ne = int(extra.size());
    const double accuracy = total ? right / total : 0.0;
    Values on_time;
    for (double t : timings) on_time.push_back(std::max(0.0, 1 - std::abs(t) / tol));
    const double timing = timings.empty() ? (matched ? 1.0 : 0.0) : mean(on_time);
    return {{"mode", "jam_sync"}, {"instrument", "chords"}, {"tolerance_ms", tol}, {"loop", loop_json(o)},
            {"reference", about(ref)}, {"take", about(take)},
            {"summary",
             {{"reference_notes", nr}, {"take_notes", played.size()}, {"matched", matched}, {"missed", nr - matched}, {"extra", ne},
              {"precision", matched + ne ? double(matched) / (matched + ne) : 0.0}, {"recall", nr ? double(matched) / nr : 0.0},
              {"note_accuracy", accuracy}, {"exact", exact}, {"timing_ms", stats(timings)}, {"timing_score", timing},
              {"tempo_ratio", nullptr}, {"velocity_scored", false}, {"intonation", nullptr},
              {"composite_score", 100 * (0.7 * accuracy + 0.3 * timing * accuracy)}}},
            {"notes", notes}, {"extra_notes", extra}};
}

std::string score_json(const std::string& job) {
    try {
        const auto j = json::parse(job);
        Options o{.mode = j.value("mode", "jam_sync"), .instrument = j.value("instrument", "midi")};
        if (j.contains("loop") && !j["loop"].is_null()) o.loop = {j["loop"][0].get<double>(), j["loop"][1].get<double>()};
        if (j.contains("end_sec") && !j["end_sec"].is_null()) o.end_sec = j["end_sec"].get<double>();
        const auto ref = j.at("ref").get<umds::Track>(), take = j.at("take").get<umds::Track>();
        return (o.instrument == "chords" ? score_chords(ref, take, o) : score(ref, take, o)).dump();
    } catch (const std::exception& e) {
        return json{{"error", e.what()}}.dump();
    }
}

}  // namespace f0craft::scoring
