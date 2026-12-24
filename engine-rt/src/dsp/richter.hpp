// Richter-tuned diatonic harmonica layout and hole/breath/bend resolver (spec §3.2).
// Pure, allocation-free after construction; safe on the DSP worker thread.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace f0craft::dsp {

enum class Breath : std::uint8_t { Blow, Draw };

struct ReedPosition {
    int hole;      // 1..10
    Breath breath;
    int bend;      // 0, or -1..-3 semitones (draw bends holes 1-6, blow bends 7-10); +1 = overblow (holes 1,4,5,6) or overdraw (7-10)
    int midi;      // sounding pitch
};

struct ResolveContext {
    std::optional<ReedPosition> expected;  // guided mode: tab position the lesson expects
    std::optional<int> prev_hole;          // last resolved hole
    bool bending_down = false;             // classifier sees a downward bend in progress
};

struct Resolution {
    ReedPosition pos;
    double cents_offset;  // midi_float relative to pos.midi
    bool ambiguous;       // another position produces the same pitch
};

class RichterHarmonica {
public:
    static constexpr std::size_t kMaxPositions = 48;

    // key: "C", "G", "Bb", "F#", ... Standard pitch ranges: G..B below C, Db..F# above.
    // overblows: also the overblows (holes 1, 4, 5, 6) and overdraws (holes 7-10), bend +1.
    explicit RichterHarmonica(std::string_view key = "C", bool overblows = false);

    // Nearest position within ±50 cents, ranked by: ability to bend down while
    // bending (hard constraint), expected tab position, continuity with prev_hole
    // (|Δhole| <= 1).
    // nullopt when no reed produces the pitch (e.g. Eb4 on a C harp: overblow only).
    std::optional<Resolution> resolve(double midi_float, const ResolveContext& ctx = {}) const;

    // True when this hole/breath reed can be bent down (it is the higher reed of its hole).
    bool can_bend_down(int hole, Breath breath) const;

    // Pitch of hole/breath/bend; nullopt if that bend doesn't exist (no overblows/overdraws).
    std::optional<int> midi_of(int hole, Breath breath, int bend) const;

    std::size_t size() const noexcept { return count_; }
    const ReedPosition& operator[](std::size_t i) const noexcept { return positions_[i]; }
    int key_offset() const noexcept { return offset_; }

private:
    std::array<ReedPosition, kMaxPositions> positions_{};
    std::size_t count_ = 0;
    int offset_ = 0;
};

// 12-hole chromatic: slide out (natural) or slide in (a semitone up).
struct ChromaticPosition {
    int hole;  // 1..12
    Breath breath;
    bool slide;
    int midi;
};

class ChromaticHarmonica {
public:
    static constexpr std::size_t kCount = 48;
    explicit ChromaticHarmonica(std::string_view key = "C");

    std::optional<int> midi_of(int hole, Breath breath, bool slide) const;
    // Lower hole first; slide out before slide in. nullopt when no reed makes the pitch.
    std::optional<ChromaticPosition> resolve(int midi) const;

    std::size_t size() const noexcept { return kCount; }
    const ChromaticPosition& operator[](std::size_t i) const noexcept { return positions_[i]; }

private:
    std::array<ChromaticPosition, kCount> positions_{};
};

// Which harmonica: the plain Richter diatonic, the same with overblows and overdraws, the 12-hole chromatic.
enum class Layout : std::uint8_t { Richter, Overblow, Chromatic };
std::optional<Layout> layout_of(std::string_view name);  // "richter" | "overblow" | "chromatic"

// The harmonica of a session, either kind. On the chromatic, bend +1 is the slide pushed in.
class Harp {
public:
    explicit Harp(std::string_view key = "C", Layout layout = Layout::Richter);
    // As RichterHarmonica::resolve; the chromatic takes the lower hole, slide out first.
    std::optional<Resolution> resolve(double midi_float, const ResolveContext& ctx = {}) const;
    Layout layout() const noexcept { return layout_; }

private:
    Layout layout_;
    RichterHarmonica diatonic_;
    ChromaticHarmonica chromatic_;
};

const char* to_string(Breath b);
const char* to_string(Layout l);
// Tab as core/harmonica.py format_tab writes it: -4, -3'', 4o (overblow), -8o (overdraw), -4+ (slide in).
std::string tab_text(const ReedPosition& p, Layout l);

}  // namespace f0craft::dsp
