#include "practice.hpp"

#include "music.hpp"
#include "scoring/scorer.hpp"

#include <algorithm>

namespace f0craft::desk {

using nlohmann::json;

umds::Track part_of(const Project& p, const te::AudioTrack& t) {
    umds::Track out{.track_id = t.itemID.toString().toStdString(), .role = "melody", .instrument = t.getName().toStdString(), .provenance = "human_verified"};
    bool first = true;
    for (auto* c : t.getClips()) {
        auto* mc = dynamic_cast<te::MidiClip*>(c);
        if (!mc) continue;
        if (first) {  // what made the first part says what made the track
            const auto said = [&](const char* k) { return mc->state[juce::Identifier(k)].toString().toStdString(); };
            if (const auto id = said("f0_track"); !id.empty()) out.track_id = id;  // the part's own, which its reports name
            if (const auto r = said("f0_role"); !r.empty()) out.role = r;
            if (const auto v = said("f0_provenance"); !v.empty()) out.provenance = v;
            if (const auto a = said("f0_algorithm"); !a.empty()) out.algorithm = a;
            first = false;
        }
        const auto clip = mc->getPosition().time;
        for (auto* n : mc->getSequence().getNotes()) {
            const auto r = n->getEditTimeRange(*mc);
            const double start = r.getStart().inSeconds();
            if (start < clip.getStart().inSeconds() || start >= clip.getEnd().inSeconds()) continue;
            auto x = note_of(*n, 0, p.bpm);
            if (x.note_id.empty()) x.note_id = "n" + std::to_string(out.notes.size());
            x.start_sec = start * p.speed();
            x.duration_sec = (std::min(r.getEnd(), clip.getEnd()) - r.getStart()).inSeconds() * p.speed();
            out.notes.push_back(std::move(x));
        }
    }
    std::stable_sort(out.notes.begin(), out.notes.end(), [](const auto& a, const auto& b) { return a.start_sec < b.start_sec; });
    return out;
}

json score_take(const umds::Track& ref_in, const json& body, const std::string& id) {
    auto played = body.at("user_take");
    played["track_id"] = "take_" + id.substr(0, 8), played["role"] = "user_take";
    const auto take = played.get<umds::Track>();
    const auto num = [&](const char* k) -> std::optional<double> {
        const auto it = body.find(k);
        return it == body.end() || it->is_null() ? std::nullopt : std::optional(it->get<double>());
    };
    scoring::Options o{.mode = body.value("mode", "jam_sync"), .instrument = body.value("instrument", "midi"), .end_sec = num("end_sec"), .start_sec = num("start_sec").value_or(0)};
    if (const auto from = num("loop_start_sec"), to = num("loop_end_sec"); from && to && *to != 0) o.loop = std::make_pair(*from, *to);
    const double least = num("min_confidence").value_or(0);
    const int by = body.value("transpose", 0);  // the part as it was played: in another key or octave
    json report;
    if (o.instrument == "chords") report = scoring::score_chords(transposed(ref_in, by), take, o);
    else {
        auto ref = transposed(ref_in, by);  // without the notes that were hidden, but for those corrected
        if (least > 0) std::erase_if(ref.notes, [least](const umds::Note& n) { return n.source != "human_edit" && n.confidence < least; });
        report = scoring::score(ref, take, o);
    }
    report["telemetry"] = body.value("telemetry", json());
    report["transpose"] = by;
    report["min_confidence"] = least;
    return {{"session_id", id}, {"user_track_id", take.track_id}, {"summary", report["summary"]}, {"report", report}};
}

static juce::File takes_dir(const juce::File& folder) { return folder.getChildFile("takes"); }

std::vector<json> takes_of(const juce::File& folder) {
    std::vector<json> out;
    if (folder == juce::File()) return out;
    for (const auto& f : takes_dir(folder).findChildFiles(juce::File::findFiles, false, "*.json")) {
        auto j = json::parse(f.loadFileAsString().toStdString(), nullptr, false);
        if (j.is_object() && j.contains("session_id")) out.push_back(std::move(j));
    }
    std::stable_sort(out.begin(), out.end(), [](const json& a, const json& b) { return a.value("created_at", "") > b.value("created_at", ""); });
    return out;
}

bool keep_take(const juce::File& folder, const json& row) {
    const auto dir = takes_dir(folder);
    return dir.createDirectory().wasOk() && dir.getChildFile(juce::File::createLegalFileName(row.value("session_id", "take")) + ".json").replaceWithText(row.dump());
}

}  // namespace f0craft::desk
