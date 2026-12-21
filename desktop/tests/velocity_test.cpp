#include "note_edit.hpp"

#include <cassert>

using namespace f0craft;
using Notes = std::vector<std::shared_ptr<const umds::Note>>;

static Notes some(std::initializer_list<std::pair<double, std::optional<int>>> v) {
    Notes out;
    int i = 0;
    for (const auto& [t, vel] : v) {
        umds::Note n;
        n.note_id = "n" + std::to_string(i++), n.start_sec = t, n.velocity = vel;
        out.push_back(std::make_shared<umds::Note>(n));
    }
    return out;
}

int main() {
    {  // drawing across notes: those between get the line, others are left out
        const auto notes = some({{0, 50}, {1, 50}, {2, 50}, {3, 50}});
        const auto r = desk::velocity_stroke(notes, 1, 20, 3, 100);
        assert(r.size() == 3 && !r.contains("n0"));
        assert(r.at("n1") == 20 && r.at("n2") == 60 && r.at("n3") == 100);
        const auto back = desk::velocity_stroke(notes, 3, 100, 1, 20);  // drawn right to left: the same line
        assert(back == r);
        assert(desk::velocity_stroke(notes, 0, 500, 0, 500).at("n0") == 127);
    }
    {  // a group moves together and keeps its differences, also at the edges
        const auto notes = some({{0, 40}, {1, 60}, {2, 100}});
        auto r = desk::velocity_group(notes, "n1", 80);
        assert(r.at("n0") == 60 && r.at("n1") == 80 && r.at("n2") == 120);
        r = desk::velocity_group(notes, "n1", 127);
        assert(r.at("n1") == 87 && r.at("n2") == 127 && r.at("n0") == 67);  // held back by the loudest
        r = desk::velocity_group(notes, "n1", 1);
        assert(r.at("n0") == 1 && r.at("n1") == 21 && r.at("n2") == 61);
    }
    {  // notes without a velocity stay without one in a group, and get one when dragged themselves
        const auto notes = some({{0, std::nullopt}, {1, 60}, {2, 70}});
        auto r = desk::velocity_group(notes, "n1", 70);
        assert(!r.contains("n0") && r.at("n1") == 70 && r.at("n2") == 80);
        r = desk::velocity_group(some({{0, std::nullopt}}), "n0", 33);
        assert(r.size() == 1 && r.at("n0") == 33);
        const auto s = desk::velocity_stroke(notes, 0, 10, 0, 10);
        assert(s.at("n0") == 10);
        assert(!notes[0]->velocity);
    }
}
