// The song library that the web Studio and the server use: read here, as it is.
#pragma once

#include "schema/umds.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace f0craft::desk {

struct Entry { std::string id, title, audio_path, artist, source_type, key; double bpm = 0; };
struct Song { Entry entry; umds::Document doc; };  // without takes and drills

std::filesystem::path library_file();  // of this computer
std::vector<Entry> songs(const std::filesystem::path& library);
Song song(const std::filesystem::path& library, const Entry& e, bool curves = true);  // curves: each note's pitch curve, most of a song's size. Throws if it can't be read.

}  // namespace f0craft::desk
