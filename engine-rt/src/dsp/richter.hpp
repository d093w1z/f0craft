// Richter-tuned diatonic harmonica layout and hole/breath/bend resolver (spec §3.2).
// Pure, allocation-free after construction; safe on the DSP worker thread.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace f0craft::dsp {

enum class Breath : std::uint8_t { Blow, Draw };

struct ReedPosition {
    int hole;      // 1..10
    Breath breath;
    int bend;      // 0, or -1..-3 semitones (draw bends holes 1-6, blow bends 7-10)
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
    static constexpr std::size_t kMaxPositions = 40;

    // key: "C", "G", "Bb", "F#", ... Standard pitch ranges: G..B below C, Db..F# above.
    explicit RichterHarmonica(std::string_view key = "C");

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

const char* to_string(Breath b);

}  // namespace f0craft::dsp
