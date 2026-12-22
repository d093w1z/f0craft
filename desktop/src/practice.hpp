// Practising a MIDI track of a project: its notes as a part of the library has them, each take scored here
// the way the API scores and stores one (api/main.py, create_session), and kept in the project's folder.
#pragma once

#include "project.hpp"

#include <nlohmann/json.hpp>

namespace f0craft::desk {

// The notes of a track's MIDI clips, in song seconds; what of a note lies outside its clip is left out. Its id,
// role, provenance and algorithm those of the part the first clip was made from (the track's id if none).
umds::Track part_of(const Project& p, const te::AudioTrack& t);
// What POST /sessions answers: {session_id, user_track_id, summary, report}. `body` as it is posted there.
// Throws std::exception if the take can't be scored.
nlohmann::json score_take(const umds::Track& ref, const nlohmann::json& body, const std::string& session_id);
// The takes kept in a project's folder, newest first: each a row as GET /sessions gives, with its "report".
std::vector<nlohmann::json> takes_of(const juce::File& folder);
bool keep_take(const juce::File& folder, const nlohmann::json& row);

}  // namespace f0craft::desk
