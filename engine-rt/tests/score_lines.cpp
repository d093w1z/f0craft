// One scoring job per line in, one report per line out: how core/scoring/test_cpp_scorer.py
// compares the C++ scorer with the Python one.
#include "scoring/scorer.hpp"

#include <iostream>

int main() {
    for (std::string line; std::getline(std::cin, line);) std::cout << f0craft::scoring::score_json(line) << '\n';
}
