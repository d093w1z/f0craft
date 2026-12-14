#include "dsp/richter.hpp"

#include <cmath>
#include <cstdlib>
#include <stdexcept>
#include <string>

namespace f0craft::dsp {
namespace {

// C harp, holes 1..10 (C4 = 60).
constexpr std::array<int, 10> kBlowC = {60, 64, 67, 72, 76, 79, 84, 88, 91, 96};
constexpr std::array<int, 10> kDrawC = {62, 67, 71, 74, 77, 81, 83, 86, 89, 93};

int offset_for_key(std::string_view key) {
    static constexpr std::pair<std::string_view, int> keys[] = {
        {"G", -5}, {"Ab", -4}, {"G#", -4}, {"A", -3}, {"Bb", -2}, {"A#", -2}, {"B", -1}, {"C", 0},
        {"Db", 1}, {"C#", 1},  {"D", 2},   {"Eb", 3}, {"D#", 3},  {"E", 4},  {"F", 5},  {"F#", 6}, {"Gb", 6}};
    for (auto [name, off] : keys)
        if (name == key) return off;
    throw std::invalid_argument("unknown harmonica key: " + std::string(key));
}

}  // namespace

const char* to_string(Breath b) { return b == Breath::Blow ? "blow" : "draw"; }

RichterHarmonica::RichterHarmonica(std::string_view key) : offset_(offset_for_key(key)) {
    for (int h = 0; h < 10; ++h) {
        const int blow = kBlowC[h] + offset_, draw = kDrawC[h] + offset_;
        positions_[count_++] = {h + 1, Breath::Blow, 0, blow};
        positions_[count_++] = {h + 1, Breath::Draw, 0, draw};
        // The higher reed bends down to a semitone above the lower one.
        const auto high = draw > blow ? Breath::Draw : Breath::Blow;
        const int top = std::max(blow, draw), depth = std::abs(draw - blow) - 1;
        for (int b = 1; b <= depth; ++b) positions_[count_++] = {h + 1, high, -b, top - b};
    }
}

bool RichterHarmonica::can_bend_down(int hole, Breath breath) const {
    for (std::size_t i = 0; i < count_; ++i)
        if (positions_[i].hole == hole && positions_[i].breath == breath && positions_[i].bend < 0) return true;
    return false;
}

std::optional<int> RichterHarmonica::midi_of(int hole, Breath breath, int bend) const {
    for (std::size_t i = 0; i < count_; ++i)
        if (const auto& p = positions_[i]; p.hole == hole && p.breath == breath && p.bend == bend) return p.midi;
    return std::nullopt;
}

std::optional<Resolution> RichterHarmonica::resolve(double midi_float, const ResolveContext& ctx) const {
    const int nearest = static_cast<int>(std::lround(midi_float));
    const ReedPosition* best = nullptr;
    int best_score = -1, matches = 0;
    for (std::size_t i = 0; i < count_; ++i) {
        const auto& p = positions_[i];
        if (p.midi != nearest) continue;
        ++matches;
        // Lexicographic rank. Bend capability is physics, so it outranks everything:
        // a reed that cannot bend down cannot be the one bending. Then expected tab
        // position > continuity > natural reed > lower hole.
        int score = 0;
        if (ctx.bending_down && (p.bend < 0 || can_bend_down(p.hole, p.breath))) score += 10000;
        if (ctx.expected && ctx.expected->hole == p.hole && ctx.expected->breath == p.breath) score += 1000;
        if (ctx.prev_hole && std::abs(*ctx.prev_hole - p.hole) <= 1) score += 100;
        if (p.bend == 0) score += 1;
        if (score > best_score) best = &p, best_score = score;  // ties keep the lower hole
    }
    if (!best) return std::nullopt;
    return Resolution{*best, (midi_float - best->midi) * 100.0, matches > 1};
}

}  // namespace f0craft::dsp
