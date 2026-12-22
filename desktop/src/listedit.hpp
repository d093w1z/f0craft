// The list editor's rules, without a window: retype a note's hole, fret or name, or its length, and the notes as CSV
// or as a .f0c file, read back the same.
#pragma once

#include "schema/umds.hpp"

#include <string>
#include <vector>

namespace f0craft::desk {

struct Retyped { bool ok = false; std::string why; umds::Note note; };
// `kind` is the instrument ("harmonica", "guitar", other: a note name like "C#4"); `key` is the harmonica's.
// Harmonica "4", "-4", "-4'"; guitar "string:fret". A tab that doesn't sound a note is refused, with the reason.
Retyped retype(const umds::Note& n, const std::string& kind, const std::string& key, const std::string& text);
Retyped set_length(const umds::Note& n, double seconds);

std::string notes_csv(const std::vector<umds::Note>& notes);
std::vector<umds::Note> notes_from_csv(const std::string& text);
std::string notes_f0c(const std::vector<umds::Note>& notes);  // every detail of each note
std::vector<umds::Note> notes_from_f0c(const std::string& text);

}  // namespace f0craft::desk
