// One scoring job per line in, one report per line out: how core/scoring/test_cpp_scorer.py
// compares the C++ scorer with the Python one.
#include "scoring/scorer.hpp"

#include <iostream>

int main() {
    using namespace f0craft;
    for (std::string line; std::getline(std::cin, line);) {
        try {
            const auto j = nlohmann::json::parse(line);
            scoring::Options o{.mode = j.value("mode", "jam_sync"), .instrument = j.value("instrument", "midi")};
            if (j.contains("loop") && !j["loop"].is_null()) o.loop = {j["loop"][0].get<double>(), j["loop"][1].get<double>()};
            if (j.contains("end_sec") && !j["end_sec"].is_null()) o.end_sec = j["end_sec"].get<double>();
            const auto ref = j.at("ref").get<umds::Track>(), take = j.at("take").get<umds::Track>();
            std::cout << (o.instrument == "chords" ? scoring::score_chords(ref, take, o) : scoring::score(ref, take, o)) << '\n';
        } catch (const std::exception& e) {
            std::cout << nlohmann::json{{"error", e.what()}} << '\n';
        }
    }
}
