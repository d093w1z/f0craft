// How a note is heard and written on each instrument, and what is played now against the part shown:
// the web Studio's instrument.ts, live.ts and bars.ts. Text is UTF-8.
#pragma once

#include "schema/umds.hpp"

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace f0craft::desk {

using Notes = std::vector<std::shared_ptr<const umds::Note>>;  // sorted by start; shared, so that a step of the history is small

std::string pitch_class(int midi);
std::string note_name(int midi);
inline bool black_key(int midi) { const int p = ((midi % 12) + 12) % 12; return p == 1 || p == 3 || p == 6 || p == 8 || p == 10; }

inline constexpr const char* kHarpKeys[] = {"G", "Ab", "A", "Bb", "B", "C", "Db", "D", "Eb", "E", "F", "F#"};
inline constexpr int kGuitar[] = {64, 59, 55, 50, 45, 40};  // string 1 (high E) to 6
inline constexpr int kFrets = 19;
int harp_reed(const std::string& key, int hole, bool draw);  // hole 1 to 10

struct Profile { const char *kind, *label; bool midi; const char* hint; };
inline constexpr Profile kProfiles[] = {
    {"keyboard", "Piano or keyboard (MIDI)", true, "Play a key"},
    {"piano", "Piano or keyboard (microphone)", false, "Play one note at a time"},
    {"guitar", "Guitar", false, "Play a single note"},
    {"harmonica", "Harmonica", false, "Play a note"},
    {"chords", "Chords on guitar or piano (mic)", false, "Strum or hold a chord"},
    {"voice", "Voice", false, "Sing a note"},
    {"melodic", "Other single-note instrument", false, "Play a note"},
};
const Profile& profile(const std::string& kind);

// Harmonica layouts, as the engine and the API name them: plain Richter, Richter with overblows, 12-hole chromatic.
inline constexpr std::pair<const char*, const char*> kHarpLayouts[] = {
    {"richter", "Diatonic"}, {"overblow", "Diatonic with overblows"}, {"chromatic", "Chromatic, 12 holes"}};
struct Spot { int hole; bool draw; int bend; };  // bend: 0, -1 to -3, or +1: an overblow, or the chromatic's slide in
// The natural reed first (lowest hole), then a bend, then an overblow; the chromatic: lowest hole, slide out first.
std::optional<Spot> harp_spot(int midi, const std::string& key, const std::string& layout = "richter");
std::string harp_tab(const Spot& s, const std::string& layout = "richter");  // −4, −3'', 4o, −8o, −4+
// How an instrument suits a tune: the whole octaves to move it by, the harmonica key with the fewest bends, the notes it lacks.
constexpr int kMaxOctave = 5;  // as far as the phone goes, and the rules look
int best_octave(const std::vector<int>& pitches, const std::string& kind, const std::string& key, const std::string& layout = "richter");
std::string best_harp(const std::vector<int>& pitches, const std::string& key, const std::string& layout = "richter");
int unplayable(const std::vector<int>& pitches, const std::string& kind, const std::string& key, const std::string& layout = "richter");
// notes a harp in `key` has only bent or overblown
int bends(const std::vector<int>& pitches, const std::string& key, const std::string& layout = "richter");
// The fret of a capo that lets a song in `root` `mode` moved by `steps` be played with open chord shapes, and the key of
// those shapes; none if the key isn't known.
std::optional<std::pair<int, std::string>> capo_for(const std::string& root, const std::string& mode, int steps);
// Moved by half steps, as the API moves a part to score it (api/main.py, transposed): the notes' pitch and the chords.
std::string moved_chord(const std::string& symbol, int by);  // "C/E" up 2: "D/F#"
umds::Chord moved(umds::Chord c, int by);
umds::Track transposed(umds::Track t, int by);  // throws std::range_error if a note leaves MIDI
umds::Note moved(umds::Note n, int by);  // as shown and heard: its pitch curve goes with it
std::optional<std::string> harp_tab(int midi, const std::string& key, const std::string& layout = "richter");
std::optional<std::pair<int, int>> guitar_spot(int midi);     // string and fret nearest the nut
std::vector<std::pair<int, int>> guitar_positions(int midi);  // every one, high string first
// For the engine's guided resolution; `written`: the notes are where the holes written on them are.
nlohmann::json harp_expected(const Notes& notes, const std::string& key, bool written = true, const std::string& layout = "richter");

std::optional<std::string> chord_name(std::vector<int> held);  // of a common triad or seventh
std::vector<int> chord_tones(const std::string& root, const std::string& quality);
std::string pretty_chord(const std::string& symbol);
struct Parsed { std::string root, quality; std::optional<std::string> bass; };
std::optional<Parsed> parse_chord(const std::string& symbol);  // "Am7/G"

// The start of the bar before or after song time t.
double bar_from(double t, int direction, const std::vector<umds::Beat>& beats, double bpm);

// --- what is played now, against the part ---
enum class Right { yes, octave, no };
struct Band { int p; double from, to; Right right; };
struct Trail {
    std::vector<Band> bands;
    std::vector<std::pair<double, double>> line;  // the pitch as it was sung or bent: song time, MIDI
    double t = -1e9;
    void extend(const std::vector<double>& heard, double at, const Notes& notes);
};
Notes surer(const Notes& notes, double least);  // what you corrected stays
std::vector<int> due_at(const Notes& notes, double t);
Right judge(int p, const std::vector<int>& due);
template <class F> std::string advice(int p, const std::vector<int>& due, F name) {  // the note in words, with where to go from it
    if (due.empty()) return name(p);
    int d = due[0];
    for (const int x : due) if (std::abs(x - p) < std::abs(d - p)) d = x;
    if (d == p) return name(p) + " ✓";
    for (const int x : due)
        if ((x - p) % 12 == 0) {
            const int n = std::abs(x - p) / 12;
            return name(p) + ", " + (n == 1 ? "an octave" : std::to_string(n) + " octaves") + (x > p ? " low" : " high");
        }
    return name(p) + (d > p ? " ↑ " : " ↓ ") + name(d);
}
struct Expected { std::vector<int> now, next; };  // the keys to play now, and the ones that come next
Expected expected_at(const Notes& notes, double at, double ahead = 2);

// Whether version `latest` ("v1.2.3" or "1.2.3") is higher than `have`; false if either is not a version.
bool newer_version(const std::string& have, const std::string& latest);

}  // namespace f0craft::desk
