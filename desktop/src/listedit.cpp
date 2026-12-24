#include "listedit.hpp"

#include "music.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <sstream>

namespace f0craft::desk {

namespace {
Retyped fail(const umds::Note& n, std::string why) { return {false, std::move(why), n}; }
Retyped to_pitch(const umds::Note& n, int p) { return {true, {}, moved(n, p - n.pitch_midi)}; }
std::string trimmed(std::string s) {
    while (!s.empty() && s.back() == ' ') s.pop_back();
    while (!s.empty() && s.front() == ' ') s.erase(s.begin());
    return s;
}
}  // namespace

Retyped retype(const umds::Note& n, const std::string& kind, const std::string& key, const std::string& in, const std::string& layout) {
    auto text = trimmed(in);
    if (text.empty()) return fail(n, "Type a value.");
    if (kind == "harmonica") {
        const std::string minus = "\xE2\x88\x92";
        std::string t;
        for (std::size_t i = 0; i < text.size(); ++i) {
            if (text.compare(i, 3, minus) == 0) { t += minus; i += 2; }
            else t += text[i] == '-' ? minus : std::string(1, text[i]);
        }
        for (int p = 0; p < 128; ++p)
            if (const auto s = harp_tab(p, key, layout); s && *s == t) return to_pitch(n, p);
        return fail(n, "A harmonica in " + key + " has no " + text + ".");
    }
    if (kind == "guitar") {
        const auto c = text.find(':');
        char *e1 = nullptr, *e2 = nullptr;
        const long s = c == std::string::npos ? 0 : std::strtol(text.c_str(), &e1, 10);
        const long f = c == std::string::npos ? 0 : std::strtol(text.c_str() + c + 1, &e2, 10);
        if (c == std::string::npos || e1 != text.c_str() + c || *e2) return fail(n, "Write it as string:fret, like 3:5.");
        if (s < 1 || s > 6) return fail(n, "The guitar has strings 1 to 6.");
        if (f < 0 || f > kFrets) return fail(n, "The guitar has frets 0 to " + std::to_string(kFrets) + ".");
        return to_pitch(n, kGuitar[s - 1] + int(f));
    }
    for (int p = 0; p < 128; ++p)
        if (note_name(p) == text) return to_pitch(n, p);
    return fail(n, "Write a note like C4 or F#3.");
}

Retyped set_length(const umds::Note& n, double seconds) {
    if (!(seconds > 0)) return fail(n, "A note needs a length above zero.");
    auto x = n;
    x.duration_sec = seconds;
    return {true, {}, x};
}

std::string cell_of(int p, const std::string& kind, const std::string& key, const std::string& layout) {
    if (kind == "harmonica") return harp_tab(p, key, layout).value_or("× " + note_name(p));
    if (kind == "guitar") {
        const auto s = guitar_spot(p);
        return s ? std::to_string(s->first) + ":" + std::to_string(s->second) : "× " + note_name(p);
    }
    return note_name(p);
}

Draft with_notes(const Draft& d, const std::set<std::string>& ids, const std::function<void(umds::Note&)>& how) {
    auto next = d;
    for (auto& p : next.notes) {
        if (!ids.contains(p->note_id)) continue;
        auto n = *p;
        how(n);
        if (n.pitch_midi != p->pitch_midi) n.cents_offset = 0, n.pitch_contour.reset(), n.instrument_meta.reset();  // measured for another pitch
        n.source = "human_edit", n.confidence = 1, p = std::make_shared<umds::Note>(std::move(n));
    }
    return next;
}

namespace {
const umds::Note* find(const Draft& d, const std::string& id) {
    for (const auto& n : d.notes) if (n->note_id == id) return n.get();
    return nullptr;
}
ListStep step(const Draft& d, const std::string& id, const Retyped& r, const char* what) {
    if (!r.ok) return {false, r.why, {}, {}};
    return {true, {}, what, with_notes(d, {id}, [&](umds::Note& x) { x = r.note; })};
}
}  // namespace

ListStep list_retype(const Draft& d, const std::string& id, const std::string& kind, const std::string& key, const std::string& text,
                     const std::string& layout) {
    const auto* n = find(d, id);
    if (!n) return {false, "That note is gone.", {}, {}};
    const auto r = retype(*n, kind, key, text, layout);
    if (r.ok && r.note.pitch_midi == n->pitch_midi) return {};
    return step(d, id, r, "Retype a note");
}

ListStep list_length(const Draft& d, const std::string& id, double seconds) {
    const auto* n = find(d, id);
    if (!n) return {false, "That note is gone.", {}, {}};
    return step(d, id, set_length(*n, seconds), "Change a length");
}

ListStep list_remove(const Draft& d, const std::string& id) {
    if (!find(d, id)) return {false, "That note is gone.", {}, {}};
    auto next = d;
    std::erase_if(next.notes, [&](const auto& n) { return n->note_id == id; });
    return {true, {}, "Delete a note", std::move(next)};
}

juce::MidiFile notes_midi(const std::vector<umds::Note>& notes, double bpm, int numerator, int denominator) {
    const double tpq = 960;
    const auto ticks = [&](double sec) { return std::max(0.0, std::round(sec * bpm / 60 * tpq)); };
    juce::MidiFile mf;
    mf.setTicksPerQuarterNote(int(tpq));
    juce::MidiMessageSequence head, seq;
    head.addEvent(juce::MidiMessage::timeSignatureMetaEvent(numerator, denominator), 0);
    head.addEvent(juce::MidiMessage::tempoMetaEvent(juce::roundToInt(60e6 / bpm)), 0);
    mf.addTrack(head);
    for (const auto& n : notes) {
        seq.addEvent(juce::MidiMessage::noteOn(1, n.pitch_midi, juce::uint8(std::clamp(n.velocity.value_or(90), 1, 127))), ticks(n.start_sec));
        seq.addEvent(juce::MidiMessage::noteOff(1, n.pitch_midi), ticks(n.start_sec + n.duration_sec));
    }
    seq.sort();
    seq.updateMatchedPairs();
    mf.addTrack(seq);
    return mf;
}

std::string notes_csv(const std::vector<umds::Note>& notes) {
    std::ostringstream o;
    o.precision(17);
    o << "note_id,pitch_midi,cents_offset,start_sec,duration_sec,velocity,confidence,source\n";
    for (const auto& n : notes) {
        o << n.note_id << ',' << n.pitch_midi << ',' << n.cents_offset << ',' << n.start_sec << ',' << n.duration_sec << ',';
        if (n.velocity) o << *n.velocity;
        o << ',' << n.confidence << ',' << n.source << '\n';
    }
    return o.str();
}

std::vector<umds::Note> notes_from_csv(const std::string& text) {
    std::vector<umds::Note> out;
    std::istringstream in(text);
    std::string line;
    std::getline(in, line);
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        std::vector<std::string> f;
        std::istringstream ls(line);
        for (std::string c; std::getline(ls, c, ',');) f.push_back(c);
        if (line.back() == ',') f.emplace_back();
        f.resize(8);
        umds::Note n;
        n.note_id = f[0], n.pitch_midi = std::atoi(f[1].c_str()), n.cents_offset = std::atof(f[2].c_str());
        n.start_sec = std::atof(f[3].c_str()), n.duration_sec = std::atof(f[4].c_str());
        if (!f[5].empty()) n.velocity = std::atoi(f[5].c_str());
        n.confidence = std::atof(f[6].c_str()), n.source = f[7];
        out.push_back(n);
    }
    return out;
}

std::string notes_f0c(const std::vector<umds::Note>& notes) {
    umds::Document d;
    umds::Track t;
    t.notes = notes;
    d.tracks.push_back(t);
    return nlohmann::json(d).dump(2);
}

std::vector<umds::Note> notes_from_f0c(const std::string& text) {
    const auto d = nlohmann::json::parse(text).get<umds::Document>();
    return d.tracks.empty() ? std::vector<umds::Note>{} : d.tracks[0].notes;
}

}  // namespace f0craft::desk
