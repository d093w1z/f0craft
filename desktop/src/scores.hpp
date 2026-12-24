// Notes as a score on paper: MusicXML, or tab as plain text for the harmonica and the guitar. No window.
#pragma once

#include "schema/umds.hpp"

#include <string>
#include <vector>

namespace f0craft::desk {

struct ScoreOptions {
    enum Kind { musicxml, harmonica_tab, guitar_tab, names };  // names: the note names, for instruments without a tab
    Kind kind = musicxml;
    double bpm = 120;
    int numerator = 4, denominator = 4;
    double hide = 0;          // notes less sure than this are left out
    std::string key = "C";    // of the harmonica
    std::string title = "Part";
};

struct Score {
    std::string text;
    int left_out = 0;    // below the hidden limit
    int unplayable = 0;  // in a tab: marked with a cross, not left out
};

// Times are from the start of the score, bar 1 beat 1. MusicXML is quantized to 1/16 or to triplets, whichever
// is nearer for the note; a note over a bar line is tied, notes together are a chord.
Score score_of(const std::vector<umds::Note>& notes, const ScoreOptions& o);

}  // namespace f0craft::desk
