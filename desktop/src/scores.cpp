#include "scores.hpp"

#include "music.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <sstream>

namespace f0craft::desk {

namespace {

constexpr int kDiv = 12;  // units to the quarter note: a 16th is 3, a triplet eighth 4

struct Ev {
    int s = 0, d = 0, g = 3, voice = 0;
    std::vector<int> pitches;
};

std::vector<int> split(int len, int g) {
    static const int straight[] = {48, 24, 12, 6, 3, 2, 1}, triplet[] = {48, 24, 16, 12, 8, 4, 3, 2, 1};
    std::vector<int> out;
    for (int k : g == 4 ? std::vector<int>(std::begin(triplet), std::end(triplet)) : std::vector<int>(std::begin(straight), std::end(straight)))
        while (len >= k) out.push_back(k), len -= k;
    return out;
}

const char* type_of(int d) {
    switch (d) {
        case 48: return "whole";
        case 24: case 16: return "half";
        case 12: case 8: return "quarter";
        case 6: case 4: return "eighth";
        case 3: case 2: return "16th";
        default: return "32nd";
    }
}

std::string escaped(const std::string& s) {
    std::string o;
    for (char c : s) o += c == '&' ? "&amp;" : c == '<' ? "&lt;" : c == '>' ? "&gt;" : c == '"' ? "&quot;" : std::string(1, c);
    return o;
}

void piece(std::ostringstream& x, const std::vector<int>& pitches, int d, int voice, bool stop, bool start) {
    static const char* step[] = {"C", "C", "D", "D", "E", "F", "F", "G", "G", "A", "A", "B"};
    static const int sharp[] = {0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1, 0};
    const bool tuplet = d == 16 || d == 8 || d == 4 || d == 2 || d == 1;
    for (std::size_t i = 0; i < std::max<std::size_t>(1, pitches.size()); ++i) {
        x << "<note>";
        if (pitches.empty()) {
            x << "<rest/>";
        } else {
            const int p = pitches[i];
            if (i) x << "<chord/>";
            x << "<pitch><step>" << step[p % 12] << "</step>";
            if (sharp[p % 12]) x << "<alter>1</alter>";
            x << "<octave>" << p / 12 - 1 << "</octave></pitch>";
        }
        x << "<duration>" << d << "</duration>";
        if (stop) x << "<tie type=\"stop\"/>";
        if (start) x << "<tie type=\"start\"/>";
        x << "<voice>" << voice + 1 << "</voice><type>" << type_of(d) << "</type>";
        if (tuplet) x << "<time-modification><actual-notes>3</actual-notes><normal-notes>2</normal-notes></time-modification>";
        if (!pitches.empty() && (stop || start)) {
            x << "<notations>";
            if (stop) x << "<tied type=\"stop\"/>";
            if (start) x << "<tied type=\"start\"/>";
            x << "</notations>";
        }
        x << "</note>\n";
    }
}

std::string xml_of(const std::vector<const umds::Note*>& notes, const ScoreOptions& o) {
    // Each note on the grid, 1/16 or triplet, whichever is nearer: its start and its end.
    std::map<std::pair<int, int>, Ev> events;
    int end = 0;
    for (const auto* n : notes) {
        const double s = n->start_sec * o.bpm / 60 * kDiv, d = n->duration_sec * o.bpm / 60 * kDiv;
        int best_s = 0, best_d = 3, best_g = 3;
        double best = 1e18;
        for (int g : {3, 4}) {
            const int qs = int(std::lround(s / g)) * g, qd = std::max(g, int(std::lround(d / g)) * g);
            if (const double err = std::abs(qs - s) + std::abs(qs + qd - (s + d)); err < best - 1e-9) best = err, best_s = qs, best_d = qd, best_g = g;
        }
        auto& e = events[{best_s, best_d}];
        e.s = best_s, e.d = best_d, e.g = best_g;
        if (std::find(e.pitches.begin(), e.pitches.end(), n->pitch_midi) == e.pitches.end()) e.pitches.push_back(n->pitch_midi);
        end = std::max(end, best_s + best_d);
    }
    std::vector<int> voice_end;
    std::vector<Ev*> order;
    for (auto& [k, e] : events) {
        std::sort(e.pitches.begin(), e.pitches.end());
        std::size_t v = 0;
        while (v < voice_end.size() && voice_end[v] > e.s) ++v;
        if (v == voice_end.size()) voice_end.push_back(0);
        voice_end[v] = e.s + e.d, e.voice = int(v);
        order.push_back(&e);
    }
    const int M = std::max(1, o.numerator * 4 * kDiv / std::max(1, o.denominator)), bars = std::max(1, (end + M - 1) / M);
    const int voices = std::max<int>(1, int(voice_end.size()));

    std::ostringstream x;
    x << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<score-partwise version=\"3.1\">\n<part-list><score-part id=\"P1\"><part-name>"
      << escaped(o.title) << "</part-name></score-part></part-list>\n<part id=\"P1\">\n";
    for (int b = 0; b < bars; ++b) {
        const int ms = b * M, me = ms + M;
        x << "<measure number=\"" << b + 1 << "\">\n";
        if (b == 0) {
            x << "<attributes><divisions>" << kDiv << "</divisions><key><fifths>0</fifths></key><time><beats>" << o.numerator
              << "</beats><beat-type>" << o.denominator << "</beat-type></time><clef><sign>G</sign><line>2</line></clef></attributes>\n"
              << "<direction><direction-type><metronome><beat-unit>quarter</beat-unit><per-minute>" << std::llround(o.bpm)
              << "</per-minute></metronome></direction-type><sound tempo=\"" << o.bpm << "\"/></direction>\n";
        }
        bool wrote = false;
        for (int v = 0; v < voices; ++v) {
            int at = ms;
            bool any = false;
            std::ostringstream y;
            for (const Ev* e : order) {
                if (e->voice != v || e->s + e->d <= ms || e->s >= me) continue;
                any = true;
                const int a = std::max(e->s, ms), z = std::min(e->s + e->d, me);
                for (int r : split(a - at, 3)) piece(y, {}, r, v, false, false);
                const auto parts = split(z - a, e->g);
                for (std::size_t i = 0; i < parts.size(); ++i) piece(y, e->pitches, parts[i], v, a > e->s || i > 0, z < e->s + e->d || i + 1 < parts.size());
                at = z;
            }
            if (!any && !(v == 0 && !wrote)) continue;
            for (int r : split(me - at, 3)) piece(y, {}, r, v, false, false);
            if (wrote) x << "<backup><duration>" << M << "</duration></backup>\n";
            x << y.str();
            wrote = true;
        }
        x << "</measure>\n";
    }
    x << "</part>\n</score-partwise>\n";
    return x.str();
}

std::string tab_of(const std::vector<const umds::Note*>& notes, const ScoreOptions& o, int& unplayable) {
    const double per_bar = o.numerator * 4.0 / std::max(1, o.denominator);
    std::map<int, std::vector<const umds::Note*>> bars;
    int last = 0;
    for (const auto* n : notes) {
        const int b = std::max(0, int(std::floor(n->start_sec * o.bpm / 60 / per_bar + 1e-6)));
        bars[b].push_back(n), last = std::max(last, b);
    }
    const bool harp = o.kind == ScoreOptions::harmonica_tab;
    std::ostringstream x;
    const bool named = o.kind == ScoreOptions::names;
    x << (harp ? "Harmonica in " + o.key : named ? std::string("Notes") : std::string("Guitar, standard tuning (string:fret)")) << "\n";
    for (int b = 0; b <= last; ++b) {
        x << "Bar " << b + 1 << ":";
        auto& v = bars[b];
        std::stable_sort(v.begin(), v.end(), [](auto* a, auto* c) { return a->start_sec < c->start_sec; });
        double at = -1;
        for (const auto* n : v) {
            const double beat = n->start_sec * o.bpm / 60;
            std::string t;
            if (named) t = note_name(n->pitch_midi);
            else if (harp) { if (const auto s = harp_tab(n->pitch_midi, o.key)) t = *s; }
            else if (const auto s = guitar_spot(n->pitch_midi)) t = std::to_string(s->first) + ":" + std::to_string(s->second);
            if (t.empty()) t = "×" + note_name(n->pitch_midi), ++unplayable;
            x << (at >= 0 && beat - at < 0.0625 ? "+" : " ") << t;
            at = at < 0 || beat - at >= 0.0625 ? beat : at;
        }
        if (v.empty()) x << " (rest)";
        x << "\n";
    }
    return x.str();
}

}  // namespace

Score score_of(const std::vector<umds::Note>& all, const ScoreOptions& o) {
    Score s;
    std::vector<const umds::Note*> notes;
    for (const auto& n : all) (o.hide > 0 && n.confidence < o.hide ? ++s.left_out, void() : notes.push_back(&n));
    std::stable_sort(notes.begin(), notes.end(), [](auto* a, auto* b) { return a->start_sec < b->start_sec; });
    s.text = o.kind == ScoreOptions::musicxml ? xml_of(notes, o) : tab_of(notes, o, s.unplayable);
    return s;
}

}  // namespace f0craft::desk
