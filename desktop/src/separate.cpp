#include "separate.hpp"

namespace f0craft::desk {

namespace {
using nlohmann::json;
std::string str(const json& j, const char* k) { return j.is_object() && j.contains(k) && j[k].is_string() ? j[k].get<std::string>() : ""; }
juce::String title(const std::string& s) {
    const auto t = juce::String(s).replaceCharacter('_', ' ');
    return t.substring(0, 1).toUpperCase() + t.substring(1);
}

// The stretch of the clip's sound, as it is in its file, into a WAV.
bool write_stretch(te::AudioClipBase& c, double from, double to, const juce::File& out) {
    std::unique_ptr<juce::AudioFormatReader> r(c.edit.engine.getAudioFileFormatManager().readFormatManager.createReaderFor(c.getAudioFile().getFile()));
    if (!r) return false;
    const auto pos = c.getPosition();
    const double sr = r->sampleRate, in = pos.getOffset().inSeconds() + from - pos.getStart().inSeconds();
    std::unique_ptr<juce::OutputStream> os = out.createOutputStream();
    if (!os) return false;
    auto w = juce::WavAudioFormat().createWriterFor(os, juce::AudioFormatWriterOptions{}.withSampleRate(sr).withNumChannels(int(r->numChannels)).withBitsPerSample(16));
    return w && w->writeFromAudioReader(*r, juce::int64(in * sr), juce::int64((to - from) * sr));
}
}  // namespace

Separating::Separating(Project& p, Server s) : p_(p), s_(std::move(s)) {}
Separating::~Separating() {
    alive_.reset();
    while (!jobs_.empty()) cancel(jobs_.front().key);
}

Separating::Job* Separating::find(int key) {
    for (auto& j : jobs_) if (j.key == key) return &j;
    return nullptr;
}
const Separating::Job* Separating::of(const te::Clip& c) const {
    for (const auto& j : jobs_) if (j.clip == c.itemID) return &j;
    return nullptr;
}

juce::String Separating::add(te::Clip& c, Into into, double from, double to) {
    auto* a = dynamic_cast<te::AudioClipBase*>(&c);
    if (!a) return "Only a clip of sound can be taken apart.";
    const auto r = c.getPosition().time;
    from = std::max(from, r.getStart().inSeconds()), to = std::min(to, r.getEnd().inSeconds());
    if (to - from < .1) return "The stretch is too short.";
    Job j;
    j.key = next_++, j.into = into, j.clip = c.itemID, j.name = c.getName(), j.from = from, j.to = to;
    j.beat = p_.edit->tempoSequence.toBeats(te::TimePosition::fromSeconds(from)).inBeats();
    j.folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getNonexistentChildFile("f0craft-separate", "");
    const auto wav = j.folder.getChildFile("stretch.wav");
    if (!j.folder.createDirectory() || !write_stretch(*a, from, to, wav)) {
        j.folder.deleteRecursively();
        return "Could not read the sound of " + j.name + ".";
    }
    jobs_.push_back(j);
    startTimer(1000);
    if (on_change) on_change();
    s_.send(wav, [this, alive = std::weak_ptr(alive_), ask = s_.ask, key = j.key](const Api::Answer& a) {
        const auto id = str(a.body, "job_id");
        if (alive.expired() || !find(key)) {  // cancelled while it uploaded
            if (!id.empty()) ask("POST", "/jobs/" + id + "/cancel", nullptr);
            return;
        }
        auto* j = find(key);
        if (!a.ok() || id.empty()) return finish(key, "Could not take apart " + j->name + ": " + (a.error.empty() ? "no job" : a.error));
        j->id = id;
        if (on_change) on_change();
    });
    return {};
}

void Separating::cancel(int key) {
    if (auto* j = find(key); j && !j->id.empty() && (j->state == "queued" || j->state == "running")) s_.ask("POST", "/jobs/" + j->id + "/cancel", nullptr);
    finish(key, {});
}

void Separating::finish(int key, const juce::String& message) {
    if (auto* j = find(key)) j->folder.deleteRecursively();
    std::erase_if(jobs_, [key](const Job& j) { return j.key == key; });
    if (jobs_.empty()) stopTimer();
    if (!alive_) return;
    if (message.isNotEmpty() && on_message) on_message(message);
    if (on_change) on_change();
}

void Separating::poll() {
    std::vector<std::pair<int, std::string>> asked;  // the answers may come at once and change the list
    for (const auto& j : jobs_)
        if (!j.id.empty() && (j.state == "queued" || j.state == "running")) asked.push_back({j.key, j.id});
    for (const auto& [key, id] : asked)
        s_.ask("GET", "/jobs/" + id, [this, alive = std::weak_ptr(alive_), key, id](const Api::Answer& a) {
            auto* j = alive.expired() ? nullptr : find(key);
            if (!j || j->state == "fetching") return;
            if (!a.ok()) {
                if (a.status) finish(key, "Could not take apart " + j->name + ": " + a.error);
                return;  // no answer: asked again in a moment
            }
            const auto state = str(a.body, "state");
            if (state == "cancelled") return finish(key, {});
            if (state == "failed") return finish(key, "Could not take apart " + j->name + ": " + str(a.body, "error"));
            if (state == "done") {
                j->state = "fetching", j->progress = 1;
                if (on_change) on_change();
                return s_.ask("GET", "/jobs/" + id + "/tracks", [this, alive, key](const Api::Answer& r) { if (!alive.expired()) results(key, r); });
            }
            j->state = state;
            if (a.body.contains("progress") && a.body["progress"].is_number()) j->progress = a.body["progress"].get<double>();
            if (on_change) on_change();
        });
}

void Separating::results(int key, const Api::Answer& a) {
    auto* j = find(key);
    if (!j) return;
    if (!a.ok() || !a.body.is_object()) return finish(key, "Could not take apart " + j->name + ": " + a.error);
    const auto tracks = a.body.value("tracks", json::array());
    if (j->into == midi) return land(*j, tracks, {});
    const auto stems = a.body.value("stems", json::array());
    if (stems.empty()) return finish(key, "No instruments were found in " + j->name + ".");
    auto files = std::make_shared<juce::Array<juce::File>>();
    const auto audio = p_.folder().getChildFile("audio");  // a name not yet there: the project takes a file of the same name and size as the same
    for (const auto& s : stems) {
        const auto t = title(s.get<std::string>());
        files->add(j->folder.getChildFile((p_.folder() == juce::File() ? t : audio.getNonexistentChildFile(t, ".wav").getFileNameWithoutExtension()) + ".wav"));
    }
    j->fetching = int(stems.size());
    const auto id = j->id;
    for (int i = 0; i < int(stems.size()); ++i)
        s_.ask("GET", "/jobs/" + id + "/stems/" + stems[std::size_t(i)].get<std::string>(), [this, alive = std::weak_ptr(alive_), key, files, i](const Api::Answer& s) {
            auto* j = alive.expired() ? nullptr : find(key);
            if (!j) return;
            if (!s.ok() || !(*files)[i].replaceWithData(s.bytes.data(), s.bytes.size())) return finish(key, "Could not fetch the parts of " + j->name + ": " + s.error);
            if (--j->fetching == 0) land(*j, {}, *files);
        });
}

void Separating::land(Job& j, const json& tracks, const juce::Array<juce::File>& stems) {
    const double at = p_.edit->tempoSequence.toTime(te::BeatPosition::fromBeats(j.beat)).inSeconds();
    int made = 0;
    if (j.into == midi) {
        p_.edit->getUndoManager().beginNewTransaction("Turn into MIDI");
        for (const auto& t : tracks) {
            umds::Track x;
            try { x = t.get<umds::Track>(); } catch (const json::exception&) { continue; }
            if (x.notes.empty()) continue;
            p_.add_notes(title(x.instrument) + (x.algorithm == "htdemucs+pyin" ? " (pitch tracker)" : ""), x, at), ++made;
        }
    } else {
        const auto r = p_.add_files(stems, at, nullptr, "Separate into parts");
        for (auto* t : r.tracks) t->setName(t->getName().upToLastOccurrenceOf(" (", false, false).trim());
        made = int(r.tracks.size());
        if (made && p_.folder() == juce::File()) j.folder.getChildFile("stretch.wav").deleteFile(), j.folder = juce::File();  // not copied: the parts play from there
    }
    const auto name = j.name;
    const auto into = j.into;
    finish(j.key, !made ? (into == midi ? "No notes were found in " : "No instruments were found in ") + name + "."
                  : into == midi ? "Turned " + name + " into " + juce::String(made) + " MIDI tracks"
                                 : "Separated " + name + " into " + juce::String(made) + " parts");
}

}  // namespace f0craft::desk
