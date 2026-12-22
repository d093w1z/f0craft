#include "music.hpp"

#include <cassert>

using namespace f0craft::desk;

int main() {
    // A tune in G that sits on a C harp in second position: G B D F G, no bends.
    const std::vector<int> g{67, 71, 74, 77, 79, 74, 71, 67};
    assert(best_harp(g, "G") == "C");
    assert(best_octave(g, "harmonica", "C") == 0);
    assert(unplayable(g, "harmonica", "C") == 0);
    // Written below every hole of the harp, moved up whole octaves; still none lost.
    const std::vector<int> low{48, 43, 48, 41, 36};
    assert(unplayable(low, "harmonica", "C") == 5);
    assert(unplayable(low, "guitar", "C") == 1);
    const int o = best_octave(low, "harmonica", "C");
    std::vector<int> moved;
    for (int p : low) moved.push_back(p + 12 * o);
    assert(unplayable(moved, "harmonica", "C") == 0);
    // One note with no reed on a C harp.
    assert(unplayable({60, 61, 64, 63}, "harmonica", "C") == 1);
    assert(best_octave({64, 64, 65, 67, 67, 65, 64, 62, 60}, "harmonica", "C") == 1);
}
