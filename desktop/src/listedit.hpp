// The list editor's rules, without a window: retype a note's hole, fret or name, or its length, and the notes as CSV
// or as a .f0c file, read back the same.
#pragma once

#include "schema/umds.hpp"
#include "sheet.hpp"

#include <juce_audio_basics/juce_audio_basics.h>

#include <functional>
#include <set>
#include <string>
#include <vector>

namespace f0craft::desk {

struct Retyped { bool ok = false; std::string why; umds::Note note; };
// `kind` is the instrument ("harmonica", "guitar", other: a note name like "C#4"); `key` is the harmonica's.
// Harmonica "4", "-4", "-4'", "4o", "-4+" (`layout` as music.hpp's); guitar "string:fret". A tab that doesn't sound a
// note is refused, with the reason.
Retyped retype(const umds::Note& n, const std::string& kind, const std::string& key, const std::string& text, const std::string& layout = "richter");
Retyped set_length(const umds::Note& n, double seconds);
std::string cell_of(int pitch, const std::string& kind, const std::string& key, const std::string& layout = "richter");  // the hole, string:fret or name

// The one way the roll and the list change notes: each of `ids` through `how`, as a person's edit. A note moved to
// another pitch loses what was measured for the old one.
Draft with_notes(const Draft& d, const std::set<std::string>& ids, const std::function<void(umds::Note&)>& how);

// A row of the list retyped, given a length or deleted: the draft after it and the step's name, or why not.
struct ListStep { bool ok = false; std::string why, what; Draft next; };
ListStep list_retype(const Draft& d, const std::string& id, const std::string& kind, const std::string& key, const std::string& text,
                     const std::string& layout = "richter");
ListStep list_length(const Draft& d, const std::string& id, double seconds);
ListStep list_remove(const Draft& d, const std::string& id);

std::string notes_csv(const std::vector<umds::Note>& notes);
std::vector<umds::Note> notes_from_csv(const std::string& text);
std::string notes_f0c(const std::vector<umds::Note>& notes);  // every detail of each note
std::vector<umds::Note> notes_from_f0c(const std::string& text);
juce::MidiFile notes_midi(const std::vector<umds::Note>& notes, double bpm, int numerator = 4, int denominator = 4);

}  // namespace f0craft::desk
