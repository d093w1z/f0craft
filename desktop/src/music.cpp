#include "music.hpp"

#include <algorithm>
#include <cmath>
#include <regex>
#include <set>

namespace f0craft::desk {

namespace {
constexpr const char* kNote[] = {"C", "C♯", "D", "E♭", "E", "F", "F♯", "G", "A♭", "A", "B♭", "B"};
constexpr int kBlow[] = {60, 64, 67, 72, 76, 79, 84, 88, 91, 96}, kDraw[] = {62, 67, 71, 74, 77, 81, 83, 86, 89, 93};  // a C harp
constexpr double kSlack = 0.12;  // a note counts for the one due this near to it
int offset(const std::string& key) {
    for (int i = 0; i < 12; ++i) if (key == kHarpKeys[i]) return i - 5;
    return 0;
}
int pc(int m) { return ((m % 12) + 12) % 12; }
}  // namespace

std::string pitch_class(int midi) { return kNote[pc(midi)]; }
std::string note_name(int midi) { return pitch_class(midi) + std::to_string(int(std::floor(midi / 12.0)) - 1); }
int harp_reed(const std::string& key, int hole, bool draw) { return (draw ? kDraw : kBlow)[hole - 1] + offset(key); }
const Profile& profile(const std::string& kind) {
    for (const auto& p : kProfiles) if (kind == p.kind) return p;
    return kProfiles[3];
}

std::optional<Spot> harp_spot(int midi, const std::string& key, const std::string& layout) {
    if (layout == "chromatic") {
        static constexpr int blow[] = {60, 64, 67, 72, 72, 76, 79, 84, 84, 88, 91, 96}, draw[] = {62, 65, 69, 71, 74, 77, 81, 83, 86, 89, 93, 95};
        for (int slide : {0, 1})
            for (int h = 1; h <= 12; ++h) {
                if (blow[h - 1] + offset(key) + slide == midi) return Spot{h, false, slide};
                if (draw[h - 1] + offset(key) + slide == midi) return Spot{h, true, slide};
            }
        return std::nullopt;
    }
    for (int h = 1; h <= 10; ++h) {
        if (harp_reed(key, h, true) == midi) return Spot{h, true, 0};
        if (harp_reed(key, h, false) == midi) return Spot{h, false, 0};
    }
    for (int h = 1; h <= 10; ++h) {
        const int b = harp_reed(key, h, false), d = harp_reed(key, h, true);
        if (d > b && midi > b && midi < d) return Spot{h, true, midi - d};
        if (b > d && midi > d && midi < b) return Spot{h, false, midi - b};
        // The lower reed overblows to a semitone above the higher one; holes 2 and 3 have none.
        if (layout == "overblow" && h != 2 && h != 3 && midi == std::max(b, d) + 1) return Spot{h, b > d, 1};
    }
    return std::nullopt;
}
std::string harp_tab(const Spot& s, const std::string& layout) {
    return (s.draw ? "−" : "") + std::to_string(s.hole) + std::string(std::size_t(std::max(0, -s.bend)), '\'') + (s.bend > 0 ? layout == "chromatic" ? "+" : "o" : "");
}
std::optional<std::string> harp_tab(int midi, const std::string& key, const std::string& layout) {
    const auto s = harp_spot(midi, key, layout);
    return s ? std::optional(harp_tab(*s, layout)) : std::nullopt;
}
std::vector<std::pair<int, int>> guitar_positions(int midi) {
    std::vector<std::pair<int, int>> out;
    for (int s = 0; s < 6; ++s) if (const int f = midi - kGuitar[s]; f >= 0 && f <= kFrets) out.emplace_back(s + 1, f);
    return out;
}
std::optional<std::pair<int, int>> guitar_spot(int midi) {
    const auto all = guitar_positions(midi);
    const auto it = std::min_element(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
    return it == all.end() ? std::nullopt : std::optional(*it);
}
namespace {
int trouble(int pitch, const std::string& kind, const std::string& key, const std::string& layout) {
    if (kind == "harmonica") { const auto s = harp_spot(pitch, key, layout); return s ? (s->bend && layout != "chromatic" ? 5 : 0) : 100; }
    if (kind == "guitar") { const auto s = guitar_spot(pitch); return s ? (s->second > 12 ? 1 : 0) : 100; }
    if (kind == "keyboard" || kind == "piano") return pitch >= 21 && pitch <= 108 ? 0 : 100;
    return 0;
}
}  // namespace
int best_octave(const std::vector<int>& pitches, const std::string& kind, const std::string& key, const std::string& layout) {
    int best = 0, cost = -1;
    for (int o : {0, -1, 1, -2, 2, -3, 3, -4, 4, -5, 5}) {
        int c = 0;
        for (int p : pitches) c += trouble(p + 12 * o, kind, key, layout);
        if (cost < 0 || c < cost) best = o, cost = c;
    }
    return best;
}
int unplayable(const std::vector<int>& pitches, const std::string& kind, const std::string& key, const std::string& layout) {
    int n = 0;
    for (int p : pitches) n += trouble(p, kind, key, layout) == 100;
    return n;
}
std::string best_harp(const std::vector<int>& pitches, const std::string& key, const std::string& layout) {
    std::string best = key;
    int cost = -1;
    std::vector<std::string> keys{key};
    for (const auto* k : kHarpKeys) keys.push_back(k);
    for (const auto& k : keys) {
        const int o = best_octave(pitches, "harmonica", k, layout);
        int c = 0;
        for (int p : pitches) c += trouble(p + 12 * o, "harmonica", k, layout);
        if (cost < 0 || c < cost) best = k, cost = c;
    }
    return best;
}
int bends(const std::vector<int>& pitches, const std::string& key, const std::string& layout) {
    int n = 0;
    for (int p : pitches) if (const auto s = harp_spot(p, key, layout); s && s->bend && layout != "chromatic") ++n;
    return n;
}
namespace {
constexpr const char* kPitches[] = {"C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};  // the API's
std::optional<int> pitch_of(const std::string& name) {
    static constexpr int letters[] = {9, 11, 0, 2, 4, 5, 7};  // A to G
    if (name.empty() || name[0] < 'A' || name[0] > 'G') return std::nullopt;
    return letters[name[0] - 'A'] + (name.size() > 1 ? name[1] == '#' ? 1 : name[1] == 'b' ? -1 : 0 : 0);
}
std::string moved_pitch(const std::string& name, int by) {
    const auto p = pitch_of(name);
    return p ? kPitches[pc(*p + by)] : name;
}
}  // namespace
std::optional<std::pair<int, std::string>> capo_for(const std::string& root, const std::string& mode, int steps) {
    const auto p = pitch_of(root);
    if (!p) return std::nullopt;
    const bool minor = mode.starts_with("min");
    const std::set<int> open = minor ? std::set<int>{9, 4, 2} : std::set<int>{0, 7, 2, 9, 4};  // Am Em Dm; C G D A E
    for (int c = 0; c < 12; ++c)
        if (open.contains(pc(*p + steps - c))) return std::pair(c, std::string(kPitches[pc(*p + steps - c)]) + (minor ? "m" : ""));
    return std::nullopt;
}
std::string moved_chord(const std::string& symbol, int by) {
    static const std::regex re(R"((^|/)([A-G][#b]?))");
    std::string out;
    auto at = symbol.cbegin();
    for (std::sregex_iterator it(symbol.begin(), symbol.end(), re), end; it != end; ++it) {
        out.append(at, symbol.cbegin() + it->position(0)), out += (*it)[1].str() + moved_pitch((*it)[2], by);
        at = symbol.cbegin() + it->position(0) + it->length(0);
    }
    return out.append(at, symbol.cend());
}
umds::Chord moved(umds::Chord c, int by) {
    if (!by) return c;
    if (!c.root.empty()) c.root = moved_pitch(c.root, by);
    if (c.bass && !c.bass->empty()) c.bass = moved_pitch(*c.bass, by);
    c.symbol = moved_chord(c.symbol, by);
    return c;
}
umds::Track transposed(umds::Track t, int by) {
    if (!by) return t;
    for (auto& n : t.notes)
        if ((n.pitch_midi += by) < 0 || n.pitch_midi > 127) throw std::range_error("moved that far, the part has notes that don't exist");
    for (auto& c : t.chords) c = moved(std::move(c), by);
    return t;
}
umds::Note moved(umds::Note n, int by) {
    if (!by) return n;
    n.pitch_midi += by;
    if (n.pitch_contour) for (auto& c : *n.pitch_contour) c.freq_hz *= std::pow(2.0, by / 12.0);
    return n;
}
nlohmann::json harp_expected(const Notes& notes, const std::string& key, bool written, const std::string& layout) {
    auto out = nlohmann::json::array();
    for (const auto& n : notes) {
        const auto& m = n->instrument_meta;
        const auto s = written && m &&m->hole.value_or(0) && (m->breath == "blow" || m->breath == "draw") ? std::optional(Spot{*m->hole, m->breath == "draw", int(std::lround(m->bend_semitones.value_or(0)))})
                                                                                               : harp_spot(n->pitch_midi, key, layout);
        if (s) out.push_back({{"start_sec", n->start_sec}, {"end_sec", n->start_sec + n->duration_sec}, {"hole", s->hole}, {"breath", s->draw ? "draw" : "blow"}, {"bend", s->bend}});
    }
    return out;
}

std::optional<std::string> chord_name(std::vector<int> held) {
    static const std::vector<std::pair<std::vector<int>, const char*>> shapes = {
        {{0, 4, 7}, ""}, {{0, 3, 7}, "m"}, {{0, 3, 6}, "dim"}, {{0, 4, 8}, "aug"}, {{0, 5, 7}, "sus4"}, {{0, 2, 7}, "sus2"},
        {{0, 4, 7, 10}, "7"}, {{0, 4, 7, 11}, "maj7"}, {{0, 3, 7, 10}, "m7"}, {{0, 3, 6, 10}, "m7♭5"}, {{0, 3, 6, 9}, "dim7"}};
    std::set<int> pcs;
    for (const int n : held) pcs.insert(pc(n));
    if (pcs.size() < 3) return std::nullopt;
    for (const int root : pcs) {
        std::vector<int> shape;
        for (const int p : pcs) shape.push_back(pc(p - root));
        std::sort(shape.begin(), shape.end());
        for (const auto& [s, name] : shapes)
            if (s == shape) {
                const int bass = pc(*std::min_element(held.begin(), held.end()));
                return std::string(kNote[root]) + name + (bass != root ? std::string("/") + kNote[bass] : "");
            }
    }
    return std::nullopt;
}
std::vector<int> chord_tones(const std::string& root, const std::string& quality) {
    static const std::vector<std::pair<const char*, std::vector<int>>> tones = {  // the first match wins
        {"min7b5", {0, 3, 6, 10}}, {"dim7", {0, 3, 6, 9}}, {"dim", {0, 3, 6}}, {"min7", {0, 3, 7, 10}}, {"minmaj7", {0, 3, 7, 11}}, {"min", {0, 3, 7}}, {"maj7", {0, 4, 7, 11}},
        {"maj", {0, 4, 7}}, {"aug", {0, 4, 8}}, {"sus2", {0, 2, 7}}, {"sus4", {0, 5, 7}}, {"7", {0, 4, 7, 10}}, {"5", {0, 7}}};
    static constexpr int letters[] = {9, 11, 0, 2, 4, 5, 7};  // A to G
    if (root.empty() || root[0] < 'A' || root[0] > 'G') return {};
    const int r = 60 + pc(letters[root[0] - 'A'] + (root.size() > 1 ? root[1] == '#' ? 1 : root[1] == 'b' ? -1 : 0 : 0));
    std::vector<int> out = {0, 4, 7};
    for (const auto& [q, t] : tones) if (quality.starts_with(q)) { out = t; break; }
    for (int& t : out) t += r;
    return out;
}
std::string pretty_chord(const std::string& s) {
    if (s.size() < 2 || s[0] < 'A' || s[0] > 'G' || (s[1] != '#' && s[1] != 'b')) return s;
    return s.substr(0, 1) + (s[1] == '#' ? "♯" : "♭") + s.substr(2);
}
std::optional<Parsed> parse_chord(const std::string& symbol) {
    static const std::regex re(R"(^\s*([A-G][#b]?)([^/]*?)(?:/([A-G][#b]?))?\s*$)");
    std::smatch m;
    if (!std::regex_match(symbol, m, re)) return std::nullopt;
    const std::string rest = m[2];
    const std::string quality = rest.empty() ? "maj" : rest == "m" ? "min" : rest[0] == 'm' && !rest.starts_with("maj") ? (rest.starts_with("min") ? rest : "min" + rest.substr(1)) : rest;
    return Parsed{m[1], quality, m[3].matched ? std::optional<std::string>(m[3]) : std::nullopt};
}

double bar_from(double t, int dir, const std::vector<umds::Beat>& beats, double bpm) {
    const double len = bpm > 0 ? 240 / bpm : 4, near = 0.4;
    std::vector<double> starts;
    for (const auto& b : beats) if (b.is_downbeat) starts.push_back(b.time_sec);
    if (starts.empty()) return dir > 0 ? (std::floor(t / len + 1e-6) + 1) * len : std::max(0.0, std::floor((t - near) / len) * len);
    if (dir > 0) {
        const auto it = std::upper_bound(starts.begin(), starts.end(), t + 1e-3);
        return it == starts.end() ? starts.back() : *it;
    }
    const auto it = std::upper_bound(starts.begin(), starts.end(), t - near);
    return it == starts.begin() ? 0 : *std::prev(it);
}

Notes surer(const Notes& notes, double least) {
    if (least <= 0) return notes;
    Notes out;
    for (const auto& n : notes) if (n->source == "human_edit" || n->confidence >= least) out.push_back(n);
    return out;
}
std::vector<int> due_at(const Notes& notes, double t) {
    std::vector<int> out;
    for (const auto& n : notes) {
        if (n->start_sec - kSlack > t) break;
        if (t <= n->start_sec + n->duration_sec + kSlack) out.push_back(n->pitch_midi);
    }
    return out;
}
Right judge(int p, const std::vector<int>& due) {
    if (std::find(due.begin(), due.end(), p) != due.end()) return Right::yes;
    return std::any_of(due.begin(), due.end(), [&](int d) { return (d - p) % 12 == 0; }) ? Right::octave : Right::no;
}
void Trail::extend(const std::vector<double>& heard, double at, const Notes& notes) {
    if (at < t - 0.3) bands.clear(), line.clear();  // back in time: a loop, or Play again
    t = at;
    const auto due = heard.empty() ? std::vector<int>{} : due_at(notes, at);
    for (const double m : heard) {
        const int p = int(std::lround(m));
        const auto right = judge(p, due);
        const auto last = std::find_if(bands.rbegin(), bands.rend(), [&](const Band& b) { return b.p == p; });
        if (last != bands.rend() && last->right == right && at - last->to < 0.1) last->to = at;
        else bands.push_back({p, at, at, right});
        if (m != std::floor(m)) line.emplace_back(at, m);
    }
}
Expected expected_at(const Notes& notes, double at, double ahead) {
    Expected e;
    double first = -1;
    for (const auto& n : notes) {
        if (n->start_sec - at >= ahead) break;
        if (n->start_sec <= at) {
            if (at < n->start_sec + n->duration_sec) e.now.push_back(n->pitch_midi);
        } else if (first < 0 || n->start_sec - first < 0.03) {
            if (first < 0) first = n->start_sec;
            e.next.push_back(n->pitch_midi);
        }
    }
    return e;
}

bool newer_version(const std::string& have, const std::string& latest) {
    static const std::regex re(R"(v?(\d{1,3})\.(\d{1,3})\.(\d{1,3}))");
    std::smatch a, b;
    if (!std::regex_match(have, a, re) || !std::regex_match(latest, b, re)) return false;
    for (int i = 1; i <= 3; ++i)
        if (const int x = std::stoi(a[i]), y = std::stoi(b[i]); x != y) return y > x;
    return false;
}

}  // namespace f0craft::desk
