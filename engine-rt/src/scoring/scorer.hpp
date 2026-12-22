// Scoring a take against a song, where there is no Python (Android). The same rules and the same
// report as core/scoring/scorer.py and chord_scorer.py, which explain them: change both together.
// core/scoring/test_cpp_scorer.py compares the two.
// Not for the real-time thread: allocates.
#pragma once

#include "schema/umds.hpp"

#include <optional>
#include <string>
#include <utility>

namespace f0craft::scoring {

struct Options {
    std::string mode = "jam_sync";     // or "dtw_practice"
    std::string instrument = "midi";   // or "audio"
    std::optional<std::pair<double, double>> loop;
    std::optional<double> end_sec;     // when the jam stopped, in continuous song time
    std::optional<double> tolerance_ms;
    double start_sec = 0;              // where it began, if inside the region: notes before it aren't expected
};

nlohmann::json score(const umds::Track& ref, const umds::Track& take, const Options& opt);
// Uses loop, end_sec and tolerance_ms. Throws std::invalid_argument if the song has no chords.
nlohmann::json score_chords(const umds::Track& ref, const umds::Track& take, const Options& opt);
// {"ref", "take", "mode", "instrument" (or "chords"), "loop", "end_sec"} in, the report or {"error"} out.
std::string score_json(const std::string& job);

}  // namespace f0craft::scoring
