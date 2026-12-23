#include "project.hpp"

#include "audio/load_stereo.hpp"

#include <tracktion_graph/tracktion_graph.h>

#include <nlohmann/json.hpp>

namespace f0craft::desk {

namespace {
using nlohmann::json;
const juce::Identifier kId("f0_id"), kCents("f0_cents"), kConfidence("f0_confidence"), kSource("f0_source"), kCurve("f0_curve"), kMeta("f0_meta"),
    kNoVelocity("f0_no_velocity"), kAlgorithm("f0_algorithm"), kProvenance("f0_provenance"), kTrack("f0_track"), kRole("f0_role"),
    kBpm("f0_bpm"), kLength("f0_length"), kRate("f0_rate"), kIs("f0_is");
const char* const kFile = "project.f0craft";
juce::File autosave_of(const juce::File& folder) { return folder.getChildFile(juce::String(kFile) + ".autosave"); }

// Written beside it and renamed: never half a file. Binary, as curves are kept so. Any thread.
bool write(const juce::ValueTree& state, const juce::File& to) {
    const juce::TemporaryFile tmp(to);
    {
        juce::FileOutputStream os(tmp.getFile());
        if (!os.openedOk()) return false;
        state.writeToStream(os);
        os.flush();
        if (os.getStatus().failed()) return false;
    }
    return tmp.overwriteTargetFileWithTemporary();
}
}  // namespace

juce::File Project::folder_for(const juce::File& data, const juce::String& name) {
    auto n = juce::File::createLegalFileName(name.replaceCharacters("/\\", "--")).trim().trimCharactersAtStart(". ").trim();
    if (n.isEmpty()) n = "Untitled";
    return data.getChildFile("projects").getChildFile(n);
}

bool Project::newer_autosave(const juce::File& folder) {
    const auto a = autosave_of(folder), f = folder.getChildFile(kFile);
    return a.existsAsFile() && (!f.existsAsFile() || a.getLastModificationTime() > f.getLastModificationTime());
}

std::unique_ptr<Project> Project::open(te::Engine& e, const juce::File& folder, bool autosaved) {
    const auto main = folder.getChildFile(kFile), from = autosaved ? autosave_of(folder) : main;
    if (!from.existsAsFile()) return nullptr;
    const auto state = te::loadEditFromFile(e, from, te::ProjectItemID{});
    if (!state.hasType(te::IDs::EDIT)) return nullptr;
    std::unique_ptr<Project> p(new Project(e, state.getProperty(kBpm, 120.0), te::loadEditFromState(e, state, main)));
    p->length_ = state.getProperty(kLength, 0.0);
    p->rate_ = state.getProperty(kRate, 1.0);
    for (auto* t : p->tracks()) {
        if (t->state[kIs] == "keys") p->keys = t;
        else if (t->state[kIs] == "recording") p->recording = t;
        else
            for (auto* c : t->getClips())
                if (auto* m = dynamic_cast<te::MidiClip*>(c)) {
                    p->parts.push_back({t, m, t->getName()});
                    break;
                }
    }
    p->ready();
    p->folder_ = folder;
    p->edit->resetChangedStatus();
    p->startTimer(2000);
    return p;
}

juce::ValueTree Project::snapshot() {
    edit->flushState();
    auto s = edit->state.createCopy();
    s.setProperty(kBpm, bpm, nullptr);
    s.setProperty(kLength, length_, nullptr);
    s.setProperty(kRate, rate_, nullptr);
    return s;
}

juce::File Project::take_in(const juce::File& audio) {
    if (folder_ == juce::File()) return audio;
    const auto dir = folder_.getChildFile("audio");
    if (audio.isAChildOf(dir)) return audio;
    const auto to = dir.getChildFile(audio.getFileName());
    if (to.existsAsFile() && to.getSize() == audio.getSize()) return to;
    dir.createDirectory();
    const juce::TemporaryFile tmp(to);
    if (!audio.copyFileTo(tmp.getFile()) || !tmp.overwriteTargetFileWithTemporary()) return audio;
    return to;
}

bool Project::save_to(const juce::File& folder) {
    if (!folder.createDirectory()) return false;
    folder_ = folder;
    edit->editFileRetriever = [f = folder.getChildFile(kFile)] { return f; };
    if (recording)
        for (auto* c : recording->getClips())
            if (const auto f = c->getSourceFileReference().getFile(); f.existsAsFile())
                if (const auto in = take_in(f); in != f) c->getSourceFileReference().setToFile(in, te::SourceFileReference::PathStyle::alwaysRelative, false);
    if (writing_.valid()) writing_.wait();
    edit->resetChangedStatus();
    if (!write(snapshot(), folder.getChildFile(kFile))) return false;
    autosave_of(folder).deleteFile();
    startTimer(2000);
    return true;
}

void Project::timerCallback() {
    if (!edit->hasChangedSinceSaved() || (writing_.valid() && writing_.wait_for(std::chrono::seconds(0)) != std::future_status::ready)) return;
    edit->resetChangedStatus();
    // The copy is made here, as Tracktion wants; the file is written on a thread of its own.
    writing_ = std::async(std::launch::async, [s = snapshot(), to = autosave_of(folder_)] { return write(s, to); });
}

void put_details(te::MidiNote& n, const umds::Note& from) {
    auto& s = n.state;
    s.setProperty(kId, juce::String(from.note_id), nullptr);
    s.setProperty(kCents, from.cents_offset, nullptr);
    s.setProperty(kConfidence, from.confidence, nullptr);
    s.setProperty(kSource, juce::String(from.source), nullptr);
    if (!from.velocity) s.setProperty(kNoVelocity, true, nullptr);
    // Curves are most of a song: kept as they are in memory, written as base64 when the edit is saved.
    static_assert(std::is_trivially_copyable_v<umds::ContourPoint>);
    if (from.pitch_contour) s.setProperty(kCurve, juce::var(from.pitch_contour->data(), from.pitch_contour->size() * sizeof(umds::ContourPoint)), nullptr);
    if (from.instrument_meta) s.setProperty(kMeta, juce::String(json(*from.instrument_meta).dump()), nullptr);
}

umds::Note note_of(const te::MidiNote& n, double clip_start_beat, double bpm) {
    const auto& s = n.state;
    umds::Note out;
    out.note_id = s[kId].toString().toStdString();
    out.pitch_midi = n.getNoteNumber();
    out.cents_offset = s[kCents];
    out.start_sec = (clip_start_beat + n.getStartBeat().inBeats()) * 60 / bpm;
    out.duration_sec = n.getLengthBeats().inBeats() * 60 / bpm;
    if (!s.hasProperty(kNoVelocity)) out.velocity = n.getVelocity();
    out.confidence = s.getProperty(kConfidence, 1.0);
    out.source = s.getProperty(kSource, "human_edit").toString().toStdString();
    if (const auto* m = s[kCurve].getBinaryData()) {
        out.pitch_contour.emplace(m->getSize() / sizeof(umds::ContourPoint));
        if (m->getSize()) std::memcpy(out.pitch_contour->data(), m->getData(), out.pitch_contour->size() * sizeof(umds::ContourPoint));
    }
    if (s.hasProperty(kMeta)) out.instrument_meta = json::parse(s[kMeta].toString().toStdString()).get<umds::InstrumentMeta>();
    return out;
}

Project::Project(te::Engine& e, double b, std::unique_ptr<te::Edit> loaded) : engine(e), edit(std::move(loaded)), bpm(b) {
    if (!edit) {
        edit = te::Edit::createEdit({.engine = engine, .editState = te::createEmptyEdit(engine), .editProjectItemID = {}});
        for (auto* t : tracks()) edit->deleteTrack(t);  // Tracktion's empty edit has a track of its own
        edit->tempoSequence.getTempo(0)->setBpm(bpm);
    }
    waves_ = te::BandlimitedWaveLookupTables::getLookupTables(engine.getDeviceManager().getSampleRate());
    engine.getDeviceManager().addChangeListener(this);
}

Project::~Project() {
    stopTimer();
    if (writing_.valid()) writing_.wait();
    engine.getDeviceManager().removeChangeListener(this);
    edit->getTransport().stop(false, true);
    parts.clear(), recording = nullptr, keys = nullptr;
}

void Project::instrument(te::AudioTrack& t, float db) {
    set_sound(t, sound_for(t.getName()));
    if (auto* v = t.getVolumePlugin()) v->setVolumeDb(db);
}

namespace {
const juce::Identifier kSound("f0_sound");
const char* const kNames[] = {"Piano", "Organ", "Bass", "Lead", "Pad", "Pluck", "Strings", "Reed", "Synth"};
struct Preset { int w1, w2; float level2, tune2, fine2, a, d, s, r, cutoff; };
using W = te::Oscillator;
const Preset kPresets[] = {
    {W::triangle, W::sine, -9, 12, 0, .002f, 1.2f, 25, .1f, 100},
    {W::sine, W::sine, -4, 12, 0, .005f, .1f, 100, .05f, 120},
    {W::saw, W::square, -6, -12, 0, .005f, .3f, 60, .1f, 60},
    {W::saw, W::square, -6, 0, 7, .01f, .1f, 80, .15f, 100},
    {W::saw, W::saw, -3, 0, 12, .6f, .5f, 80, 1.2f, 75},
    {W::saw, W::triangle, -6, 12, 0, .001f, .35f, 0, .15f, 85},
    {W::saw, W::saw, -3, 0, -10, .25f, .3f, 85, .5f, 85},
    {W::square, W::triangle, -8, 12, 0, .04f, .1f, 85, .12f, 90},
    {W::sine, W::none, 0, 0, 0, .1f, .1f, 80, .1f, 135},  // no filter
};
te::Plugin* synth_in(te::AudioTrack& t) {
    for (auto* p : t.pluginList)
        if (dynamic_cast<te::FourOscPlugin*>(p) || dynamic_cast<te::SamplerPlugin*>(p)) return p;
    return nullptr;
}
int note_number(juce::String s) {
    s = s.trim().toUpperCase();
    if (s.isNotEmpty() && s.containsOnly("0123456789")) return s.getIntValue() <= 127 ? s.getIntValue() : -1;
    static const int step[] = {9, 11, 0, 2, 4, 5, 7};  // A to G
    if (s.length() < 2 || s[0] < 'A' || s[0] > 'G') return -1;
    int n = step[s[0] - 'A'], i = 1;
    if (s[i] == '#') ++n, ++i;
    else if (s[i] == 'B') --n, ++i;
    const auto oct = s.substring(i);
    if (oct.isEmpty() || !oct.containsOnly("-0123456789")) return -1;
    n += (oct.getIntValue() + 1) * 12;
    return n >= 0 && n <= 127 ? n : -1;
}
}  // namespace

const char* Project::sound_name(Sound s) { return kNames[int(s)]; }
Project::Sound Project::sound_for(const juce::String& part_name) {
    const auto n = part_name.toLowerCase();
    const auto has = [&](std::initializer_list<const char*> words) {
        for (auto* w : words) if (n.contains(w)) return true;
        return false;
    };
    if (has({"bass"})) return Sound::bass;
    if (has({"organ"})) return Sound::organ;
    if (has({"string", "violin", "viola", "cello"})) return Sound::strings;
    if (has({"pad", "choir", "synth"})) return Sound::pad;
    if (has({"guitar", "pluck", "harp", "banjo", "ukulele"})) return Sound::pluck;
    if (has({"harmonica", "flute", "sax", "clarinet", "oboe", "reed", "accordion"})) return Sound::reed;
    if (has({"lead", "vocal", "voice", "melody", "sing", "trumpet"})) return Sound::lead;
    if (has({"piano", "keys"})) return Sound::piano;
    return Sound::plain;
}
std::vector<Project::SampleKey> Project::sample_map(const juce::File& folder) {
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::map<int, juce::File> by;
    for (const auto& f : folder.findChildFiles(juce::File::findFiles, false))
        if (formats.findFormatForFileExtension(f.getFileExtension()))
            if (const int k = note_number(f.getFileNameWithoutExtension()); k >= 0 && !by.count(k)) by[k] = f;
    std::vector<SampleKey> out;
    for (auto& [k, f] : by) out.push_back({f, k, 0, 127});
    for (std::size_t i = 0; i < out.size(); ++i) {
        if (i > 0) out[i].low = (out[i - 1].key + out[i].key) / 2 + 1;
        if (i + 1 < out.size()) out[i].high = (out[i].key + out[i + 1].key) / 2;
    }
    return out;
}
void Project::set_sound(te::AudioTrack& t, Sound s) {
    while (auto* p = synth_in(t)) p->deleteFromParent();
    auto p = edit->getPluginCache().createNewPlugin(te::FourOscPlugin::xmlTypeName, {});
    t.pluginList.insertPlugin(p, 0, nullptr);
    auto& f = static_cast<te::FourOscPlugin&>(*p);
    const auto& x = kPresets[int(s)];
    auto* um = &edit->getUndoManager();  // with the track's own step, so that undo takes it whole
    f.oscParams[0]->waveShapeValue.setValue(x.w1, um);
    f.oscParams[1]->waveShapeValue.setValue(x.w2, um);
    f.oscParams[1]->levelValue.setValue(x.level2, um), f.oscParams[1]->tuneValue.setValue(x.tune2, um), f.oscParams[1]->fineTuneValue.setValue(x.fine2, um);
    f.ampAttackValue.setValue(x.a, um), f.ampDecayValue.setValue(x.d, um), f.ampSustainValue.setValue(x.s, um), f.ampReleaseValue.setValue(x.r, um);
    f.filterTypeValue.setValue(x.cutoff >= 135 ? 0 : 1, um), f.filterFreqValue.setValue(x.cutoff, um);
    // What the synth plays is its parameters': they don't follow a value set beneath them by themselves.
    for (auto* a : f.getAutomatableParameters()) a->updateFromAttachedValue();
    t.state.setProperty(kSound, kNames[int(s)], um);
}
juce::String Project::set_samples(te::AudioTrack& t, const juce::File& folder) {
    const auto map = sample_map(folder);
    if (map.empty()) return "No samples named by note in " + folder.getFileName() + ". Name them like C4.wav or 60.wav.";
    while (auto* p = synth_in(t)) p->deleteFromParent();
    auto p = edit->getPluginCache().createNewPlugin(te::SamplerPlugin::xmlTypeName, {});
    t.pluginList.insertPlugin(p, 0, nullptr);
    auto& s = static_cast<te::SamplerPlugin&>(*p);
    for (const auto& k : map) {
        const auto err = s.addSound(k.file.getFullPathName(), k.file.getFileNameWithoutExtension(), 0, 0, 0);
        if (err.isNotEmpty()) continue;
        const int i = s.getNumSounds() - 1;
        s.setSoundParams(i, k.key, k.low, k.high);
        s.setSoundOpenEnded(i, true);
    }
    t.state.setProperty(kSound, "Samples: " + folder.getFileName(), nullptr);
    return {};
}
juce::String Project::sound_of(te::AudioTrack& t) { return synth_in(t) ? t.state[kSound].toString() : juce::String(); }
void Project::set_tone(te::AudioTrack& t, float bright) {
    if (auto* f = dynamic_cast<te::FourOscPlugin*>(synth_in(t))) f->filterFreq->setParameter(std::clamp(bright, 0.f, 1.f) * 135, juce::sendNotification);
}
void Project::set_release(te::AudioTrack& t, float sec) {
    if (auto* f = dynamic_cast<te::FourOscPlugin*>(synth_in(t))) f->ampRelease->setParameter(std::clamp(sec, .001f, 10.f), juce::sendNotification);
}
float Project::tone_of(te::AudioTrack& t) {
    auto* f = dynamic_cast<te::FourOscPlugin*>(synth_in(t));
    return f ? f->filterFreq->getCurrentValue() / 135 : -1;
}
float Project::release_of(te::AudioTrack& t) {
    auto* f = dynamic_cast<te::FourOscPlugin*>(synth_in(t));
    return f ? f->ampRelease->getCurrentValue() : -1;
}

void Project::hear_keys(bool on, float db) {
    if (!keys) return;
    keys->setMute(!on);
    if (auto* v = keys->getVolumePlugin()) v->setVolumeDb(db);
}

void Project::ready() {
    if (!keys) {
        keys = edit->insertNewAudioTrack(te::TrackInsertPoint::getEndOfTracks(*edit), nullptr);
        keys->setName("Keys");
        keys->state.setProperty(kIs, "keys", nullptr);
        instrument(*keys, -6);
    }
    if (!edit->getMasterPluginList().findFirstPluginOfType<te::LevelMeterPlugin>())  // the master's meter
        edit->getMasterPluginList().insertPlugin(te::LevelMeterPlugin::create(), -1);
    edit->getUndoManager().clearUndoHistory();
    edit->getTransport().ensureContextAllocated();
    listen_to_keys();
}

std::unique_ptr<Project> Project::empty(te::Engine& e, double bpm) {
    std::unique_ptr<Project> p(new Project(e, bpm));
    p->ready();
    return p;
}

std::unique_ptr<Project> Project::from_song(te::Engine& e, const Song& s) {
    const auto& g = s.doc.global_analysis;
    std::unique_ptr<Project> p(new Project(e, g.tempo ? g.tempo->bpm : 120.0));
    auto& edit = *p->edit;
    const double bpm = p->bpm;
    if (g.time_signature) edit.tempoSequence.getTimeSig(0)->setStringTimeSig(juce::String(g.time_signature->numerator) + "/" + juce::String(g.time_signature->denominator));
    p->length_ = s.doc.metadata.duration_sec;
    for (const auto& t : s.doc.tracks)
        for (const auto& n : t.notes) p->length_ = std::max(p->length_, n.start_sec + n.duration_sec);

    for (const auto& t : s.doc.tracks) {
        if (t.notes.empty()) continue;
        auto name = juce::String(t.instrument).replaceCharacter('_', ' ');  // as the web Studio says it
        if (t.algorithm == "htdemucs+pyin") name << " (pitch tracker)";
        else if (t.provenance == "human_verified") name << " (checked)";
        name = name.substring(0, 1).toUpperCase() + name.substring(1);
        p->add_midi_track(name);
        fill(*p->parts.back().clip, t, [bpm](double s) { return s * bpm / 60; }, nullptr);
    }
    p->ready();
    return p;
}

void Project::fill(te::MidiClip& clip, const umds::Track& t, const std::function<double(double)>& beat, juce::UndoManager* um) {
    clip.setName(juce::String(t.track_id));
    clip.state.setProperty(kTrack, juce::String(t.track_id), nullptr);
    clip.state.setProperty(kRole, juce::String(t.role), nullptr);
    clip.state.setProperty(kProvenance, juce::String(t.provenance), nullptr);
    if (t.algorithm) clip.state.setProperty(kAlgorithm, juce::String(*t.algorithm), nullptr);
    auto& list = clip.getSequence();
    for (const auto& n : t.notes) {
        const double b = beat(n.start_sec);
        auto tree = te::createValueTree(te::IDs::NOTE, te::IDs::p, n.pitch_midi, te::IDs::b, b, te::IDs::l, beat(n.start_sec + n.duration_sec) - b,
                                        te::IDs::v, n.velocity.value_or(90), te::IDs::c, 0);
        te::MidiNote note(tree);
        put_details(note, n);
        list.state.addChild(tree, -1, um);
    }
}

te::AudioTrack::Ptr Project::add_notes(const juce::String& name, const umds::Track& t, double at_sec) {
    const auto& ts = edit->tempoSequence;
    const auto at = te::TimePosition::fromSeconds(std::max(0.0, at_sec));
    const double from = ts.toBeats(at).inBeats();
    double end = 0;
    for (const auto& n : t.notes) end = std::max(end, n.start_sec + n.duration_sec);
    auto track = add_midi_track(name);
    auto& clip = *parts.back().clip;
    clip.setPosition({{at, at + te::TimeDuration::fromSeconds(std::max(end, 1.0))}, {}});
    fill(clip, t, [&](double s) { return ts.toBeats(at + te::TimeDuration::fromSeconds(s)).inBeats() - from; }, &edit->getUndoManager());
    return track;
}

te::AudioTrack::Ptr Project::add_audio_track(const juce::String& name) {
    // Before the keys, which stay last.
    const auto all = tracks();
    const int k = keys ? all.indexOf(keys.get()) : -1;
    auto track = edit->insertNewAudioTrack(k >= 0 ? te::TrackInsertPoint(nullptr, k > 0 ? all[k - 1] : nullptr) : te::TrackInsertPoint::getEndOfTracks(*edit), nullptr);
    track->setName(name);
    return track;
}

te::AudioTrack::Ptr Project::add_midi_track(const juce::String& name) {
    auto track = add_audio_track(name);
    instrument(*track, -12);
    auto clip = track->insertMIDIClip(name, {te::TimePosition(), te::TimePosition::fromSeconds((length_ + 1) / rate_)}, nullptr);
    parts.push_back({track, clip, name});
    return track;
}

void Project::set_bpm(double to) {
    edit->getUndoManager().beginNewTransaction("Tempo");
    for (auto* t : edit->tempoSequence.getTempos()) t->setBpm(to);
    bpm = to;
}

Project::Imported Project::add_files(const juce::Array<juce::File>& files, double at_sec, te::AudioTrack* onto, const juce::String& step) {
    Imported r;
    r.was_empty = true;
    for (auto* t : tracks()) if (t != keys.get() && t->getClips().size() > 0) r.was_empty = false;
    edit->getUndoManager().beginNewTransaction(step);
    const auto at =te::TimePosition::fromSeconds(std::max(0.0, at_sec));
    for (const auto& f : files) {
        const auto name = f.getFileNameWithoutExtension();
        if (f.hasFileExtension("mid;midi")) {
            juce::MidiFile mf;
            juce::FileInputStream in(f);
            if (!in.openedOk() || !mf.readFrom(in) || mf.getTimeFormat() <= 0) { r.bad.push_back(f.getFileName()); continue; }
            const double ppq = mf.getTimeFormat();
            struct N { int pitch, vel; double b, l; };
            std::map<int, std::vector<N>> by_channel;
            for (int i = 0; i < mf.getNumTracks(); ++i) {
                auto seq = *mf.getTrack(i);
                seq.updateMatchedPairs();
                for (auto* e : seq) {
                    const auto& m = e->message;
                    if (m.isTempoMetaEvent() && !r.bpm) r.bpm = 60 / m.getTempoSecondsPerQuarterNote();
                    if (!m.isNoteOn() || !e->noteOffObject) continue;
                    const double b = m.getTimeStamp() / ppq;
                    by_channel[m.getChannel()].push_back({m.getNoteNumber(), m.getVelocity(), b, std::max(.05, e->noteOffObject->message.getTimeStamp() / ppq - b)});
                }
            }
            if (by_channel.empty()) { r.bad.push_back(f.getFileName()); continue; }
            for (const auto& [ch, notes] : by_channel) {
                double end = 1;
                for (const auto& n : notes) end = std::max(end, n.b + n.l);
                const auto label = by_channel.size() > 1 ? name + " " + juce::String(ch) : name;
                auto track = add_audio_track(label);
                instrument(*track, -12);
                const auto from = edit->tempoSequence.toBeats(at);
                auto clip = track->insertMIDIClip(label, {at, edit->tempoSequence.toTime(from + te::BeatDuration::fromBeats(end))}, nullptr);
                parts.push_back({track, clip, label});
                for (const auto& n : notes)
                    clip->getSequence().state.addChild(te::createValueTree(te::IDs::NOTE, te::IDs::p, n.pitch, te::IDs::b, n.b, te::IDs::l, n.l, te::IDs::v, n.vel, te::IDs::c, 0), -1, nullptr);
                r.tracks.push_back(track.get());
            }
            continue;
        }
        const te::AudioFile file(engine, f);
        if (!file.isValid() || file.getLength() <= 0) { r.bad.push_back(f.getFileName()); continue; }
        const auto in = take_in(f);
        const bool here = files.size() == 1 && onto && !std::any_of(parts.begin(), parts.end(), [&](const Part& p) { return p.track.get() == onto; });
        te::AudioTrack::Ptr track = here ? te::AudioTrack::Ptr(onto) : add_audio_track(name);
        track->insertWaveClip(name, in, {{at, at + te::TimeDuration::fromSeconds(file.getLength())}, {}}, false);
        r.tracks.push_back(track.get());
    }
    return r;
}

void Project::remove_track(te::AudioTrack& t) {
    edit->getUndoManager().beginNewTransaction("Remove track");
    std::erase_if(parts, [&](const Part& p) { return p.track.get() == &t; });
    if (recording.get() == &t) recording = nullptr;
    edit->deleteTrack(&t);
}
te::AudioTrack::Ptr Project::duplicate_track(te::AudioTrack& t) {
    edit->getUndoManager().beginNewTransaction("Duplicate track");
    return dynamic_cast<te::AudioTrack*>(edit->copyTrack(&t, te::TrackInsertPoint(nullptr, &t)).get());
}
void Project::rename_track(te::AudioTrack& t, const juce::String& name) { edit->getUndoManager().beginNewTransaction("Rename track"), t.setName(name); }
void Project::move_track(te::AudioTrack& t, int to) {
    juce::Array<te::AudioTrack*> others;
    for (auto* x : tracks()) if (x != &t && x != keys.get()) others.add(x);
    to = std::clamp(to, 0, others.size());
    edit->getUndoManager().beginNewTransaction("Move track");
    if (to > 0) return edit->moveTrack(&t, te::TrackInsertPoint(nullptr, others[to - 1]));
    // First: Tracktion's "after nothing" is not before the first.
    const int cur = edit->state.indexOf(t.state), at = others.isEmpty() ? cur : edit->state.indexOf(others[0]->state);
    if (cur >= 0 && at >= 0) edit->state.moveChild(cur, cur < at ? at - 1 : at, &edit->getUndoManager());
}
void Project::set_track_colour(te::AudioTrack& t, juce::Colour c) { edit->getUndoManager().beginNewTransaction("Track colour"), t.setColour(c); }
void Project::set_mute(te::AudioTrack& t, bool on) {
    edit->getUndoManager().beginNewTransaction("Mute");
    t.state.setProperty(te::IDs::mute, on, &edit->getUndoManager());
}
void Project::set_solo(te::AudioTrack& t, bool on) {
    edit->getUndoManager().beginNewTransaction("Solo");
    t.state.setProperty(te::IDs::solo, on, &edit->getUndoManager());
}
void Project::set_arm(te::AudioTrack& t, bool on) {
    edit->getUndoManager().beginNewTransaction("Arm");
    t.state.setProperty(juce::Identifier("f0_arm"), on, &edit->getUndoManager());
}
void Project::set_monitor(te::AudioTrack& t, const juce::String& mode) {
    edit->getUndoManager().beginNewTransaction("Monitoring");
    t.state.setProperty(juce::Identifier("f0_monitor"), mode, &edit->getUndoManager());
}
static void one_step(te::Edit& e, double& last) {
    const double now = juce::Time::getMillisecondCounterHiRes();
    if (now - last > 600) e.getUndoManager().beginNewTransaction("Mix");
    last = now;
}
void Project::set_volume(te::AudioTrack& t, float db) {
    if (auto* p = t.getVolumePlugin()) one_step(*edit, changed_volume_), p->setVolumeDb(db);
}
void Project::set_pan(te::AudioTrack& t, float pan) {
    if (auto* p = t.getVolumePlugin()) one_step(*edit, changed_volume_), p->setPan(pan);
}
void Project::set_master_volume(float db) {
    if (auto p = edit->getMasterVolumePlugin()) one_step(*edit, changed_volume_), p->setVolumeDb(db);
}
const char* Project::effect_name(Effect e) {
    static const char* n[] = {"Equaliser", "Compressor", "Reverb", "Delay", "Chorus"};
    return n[int(e)];
}
static te::PluginList& list_of(te::Edit& e, te::AudioTrack* t) { return t ? t->pluginList : e.getMasterPluginList(); }
static bool is_effect(te::Plugin* x) {
    return dynamic_cast<te::EqualiserPlugin*>(x) || dynamic_cast<te::CompressorPlugin*>(x) || dynamic_cast<te::ReverbPlugin*>(x) ||
           dynamic_cast<te::DelayPlugin*>(x) || dynamic_cast<te::ChorusPlugin*>(x) || dynamic_cast<te::ExternalPlugin*>(x);
}
// Before the volume, as one undo step.
static te::Plugin* insert_effect(te::Edit& edit, te::AudioTrack* t, te::Plugin::Ptr p) {
    auto& list = list_of(edit, t);
    int at = 0, n = 0;
    for (auto* x : list) {
        if (dynamic_cast<te::VolumeAndPanPlugin*>(x)) at = n;
        ++n;
    }
    if (!p) return nullptr;
    list.insertPlugin(p, at, nullptr);
    return p.get();
}
std::vector<te::Plugin*> Project::effects_of(te::AudioTrack* t) {
    std::vector<te::Plugin*> v;
    for (auto* x : list_of(*edit, t))
        if (is_effect(x)) v.push_back(x);
    return v;
}
te::Plugin* Project::add_effect(te::AudioTrack* t, Effect e) {
    static const char* types[] = {te::EqualiserPlugin::xmlTypeName, te::CompressorPlugin::xmlTypeName, te::ReverbPlugin::xmlTypeName,
                                  te::DelayPlugin::xmlTypeName, te::ChorusPlugin::xmlTypeName};
    edit->getUndoManager().beginNewTransaction("Add effect");
    return insert_effect(*edit, t, edit->getPluginCache().createNewPlugin(types[int(e)], {}));
}
te::Plugin* Project::add_plugin(te::AudioTrack* t, const juce::PluginDescription& d) {
    edit->getUndoManager().beginNewTransaction("Add plugin");
    return insert_effect(*edit, t, edit->getPluginCache().createNewPlugin(te::ExternalPlugin::xmlTypeName, d));
}
void Project::remove_effect(te::Plugin& p) {
    edit->getUndoManager().beginNewTransaction("Remove effect");
    p.deleteFromParent();
}
void Project::move_effect(te::AudioTrack* t, te::Plugin& p, int to) {
    const auto fx = effects_of(t);
    to = std::clamp(to, 0, int(fx.size()) - 1);
    auto parent = p.state.getParent();
    if (!parent.isValid() || fx[std::size_t(to)] == &p) return;
    edit->getUndoManager().beginNewTransaction("Move effect");
    parent.moveChild(parent.indexOf(p.state), parent.indexOf(fx[std::size_t(to)]->state), &edit->getUndoManager());
}
void Project::bypass_effect(te::Plugin& p, bool on) {
    edit->getUndoManager().beginNewTransaction(on ? "Bypass effect" : "Use effect");
    p.setEnabled(!on);
}
void Project::set_effect_param(te::Plugin& p, int index, float value) {
    if (auto a = p.getAutomatableParameter(index)) one_step(*edit, changed_volume_), a->setParameter(value, juce::sendNotification);
}
void Project::set_master_pan(float pan) {
    if (auto p = edit->getMasterVolumePlugin()) one_step(*edit, changed_volume_), p->setPan(pan);
}

// --- automation ---

std::vector<te::AutomatableParameter*> Project::automatable(te::AudioTrack& t) {
    std::vector<te::AutomatableParameter*> v;
    if (auto* p = t.getVolumePlugin()) v.push_back(p->volParam.get()), v.push_back(p->panParam.get());
    for (auto* x : t.pluginList)
        if (is_effect(x)) for (auto* a : x->getAutomatableParameters()) v.push_back(a);
    return v;
}
int Project::add_point(te::AutomatableParameter& a, double sec, float value) {
    step("Add point");
    return a.getCurve().addPoint(te::TimePosition::fromSeconds(std::max(0.0, sec)), a.getValueRange().clipValue(value), 0, &edit->getUndoManager());
}
int Project::move_point(te::AutomatableParameter& a, int index, double sec, float value) {
    step("Move point");
    return a.getCurve().movePoint(index, te::TimePosition::fromSeconds(std::max(0.0, sec)), a.getValueRange().clipValue(value), std::nullopt, false, &edit->getUndoManager());
}
void Project::remove_point(te::AutomatableParameter& a, int index) {
    step("Remove point");
    a.getCurve().removePoint(index, &edit->getUndoManager());
}

// --- tempo and metre ---

std::vector<Project::TempoChange> Project::tempo_changes() const {
    std::vector<TempoChange> v;
    auto& ts = edit->tempoSequence;
    const auto bar_of = [&](te::BeatPosition b) { return ts.toBarsAndBeats(ts.toTime(b)).bars; };
    for (auto* t : ts.getTempos()) {
        auto& sig = ts.getTimeSigAt(t->getStartBeat());
        v.push_back({bar_of(t->getStartBeat()), t->getBpm() / rate_, sig.numerator.get(), sig.denominator.get()});
    }
    for (auto* s : ts.getTimeSigs())
        if (const int bar = bar_of(s->startBeatNumber.get()); std::none_of(v.begin(), v.end(), [bar](const TempoChange& c) { return c.bar == bar; }))
            v.push_back({bar, ts.getTempoAt(s->startBeatNumber.get()).getBpm() / rate_, s->numerator.get(), s->denominator.get()});
    std::sort(v.begin(), v.end(), [](const TempoChange& a, const TempoChange& b) { return a.bar < b.bar; });
    return v;
}
void Project::set_tempo_change(int bar, double bpm_to, int num, int den) {
    auto& ts = edit->tempoSequence;
    bar = std::max(0, bar);
    step("Tempo change");
    te::EditTimecodeRemapperSnapshot snap;
    snap.savePreChangeState(*edit);
    const auto beat = ts.toBeats(te::tempo::BarsAndBeats{.bars = bar});
    te::TempoSetting* tempo = nullptr;
    for (auto* t : ts.getTempos()) if (std::abs((t->getStartBeat() - beat).inBeats()) < 1e-6) tempo = t;
    if (!tempo) tempo = ts.insertTempo(beat, bpm_to * rate_, 1.0f).get();
    for (auto* t : ts.getTempos()) t->set(t->getStartBeat(), t == tempo ? std::clamp(bpm_to, 20.0, 300.0) * rate_ : t->getBpm(), 1.0f, false);  // steps, not ramps
    te::TimeSigSetting* sig = nullptr;
    for (auto* s : ts.getTimeSigs()) if (std::abs((s->startBeatNumber.get() - beat).inBeats()) < 1e-6) sig = s;
    if (!sig) sig = ts.insertTimeSig(ts.toTime(beat)).get();
    sig->numerator = std::clamp(num, 1, 32), sig->denominator = den == 2 || den == 8 || den == 16 ? den : 4;
    snap.remapEdit(*edit);
    if (bar == 0) bpm = bpm_to;
}
void Project::remove_tempo_change(int bar) {
    if (bar <= 0) return;
    auto& ts = edit->tempoSequence;
    const auto beat = ts.toBeats(te::tempo::BarsAndBeats{.bars = bar});
    step("Remove tempo change");
    te::EditTimecodeRemapperSnapshot snap;
    snap.savePreChangeState(*edit);
    for (int i = ts.getNumTempos(); --i > 0;) if (std::abs((ts.getTempo(i)->getStartBeat() - beat).inBeats()) < 1e-6) ts.removeTempo(i, false);
    for (int i = ts.getNumTimeSigs(); --i > 0;) if (std::abs((ts.getTimeSig(i)->startBeatNumber.get() - beat).inBeats()) < 1e-6) ts.removeTimeSig(i);
    snap.remapEdit(*edit);
}
double Project::bar_time(int bar) const {
    return edit->tempoSequence.toTime(te::tempo::BarsAndBeats{.bars = bar}).inSeconds() * rate_;
}
void Project::set_follows_tempo(te::Clip& c, bool on) {
    step(on ? "Follow the tempo" : "Stay in time");
    c.setSyncType(on ? te::Clip::syncBarsBeats : te::Clip::syncAbsolute);
}

// --- clips ---

static double to_ms(double t) { return std::max(0.0, std::round(t * 1000) / 1000); }
static te::TimePosition at_(double t) { return te::TimePosition::fromSeconds(t); }

void Project::drag_begin(const juce::String& what) { dragging_ = false, step(what), dragging_ = true; }
juce::String Project::refusal(const te::Clip& c, const te::AudioTrack& t) {
    if (!dynamic_cast<const te::MidiClip*>(&c)) return {};
    for (auto* p : t.pluginList) if (p->isSynth()) return {};
    return "A MIDI clip needs a track with an instrument; " + t.getName() + " plays audio";
}
juce::String Project::move_clip(te::Clip& c, double at, te::AudioTrack* to) {
    if (to && to != c.getTrack()) if (auto why = refusal(c, *to); why.isNotEmpty()) return why;
    step("Move clip");
    if (to && to != c.getTrack()) c.moveTo(*to);
    c.setStart(at_(to_ms(at)), false, true);
    return {};
}
void Project::trim_start(te::Clip& c, double at) {
    const auto p = c.getPosition();
    const double s = p.getStart().inSeconds(), lo = c.isLooping() ? 0 : s - p.getOffset().inSeconds();
    step("Trim clip");
    c.setStart(at_(std::clamp(to_ms(at), to_ms(lo), p.getEnd().inSeconds() - .001)), true, false);
}
void Project::trim_end(te::Clip& c, double at) {
    const auto p = c.getPosition();
    const double s = p.getStart().inSeconds();
    double hi = 1e9;
    if (auto* a = dynamic_cast<te::AudioClipBase*>(&c); a && !c.isLooping())
        hi = s - p.getOffset().inSeconds() + a->getSourceLength().inSeconds() / std::max(1e-6, a->getSpeedRatio());
    step("Trim clip");
    c.setEnd(at_(std::clamp(to_ms(at), s + .001, std::max(s + .001, hi))), true);
}
void Project::loop_to(te::Clip& c, double end) {
    step("Loop clip");
    if (!c.isLooping()) {
        const auto p = c.getPosition();
        c.setLoopRange({te::toPosition(p.getOffset()), p.getLength()});
        c.setOffset({});
    }
    const double s = c.getPosition().getStart().inSeconds();
    c.setEnd(at_(std::max(s + .001, to_ms(end))), true);
}
void Project::set_fades(te::AudioClipBase& c, double in, double out) {
    const double len = c.getPosition().getLength().inSeconds();
    in = std::clamp(to_ms(in), 0.0, len), out = std::clamp(to_ms(out), 0.0, len - in);
    step("Fade");
    c.setFadeIn(te::TimeDuration::fromSeconds(in)), c.setFadeOut(te::TimeDuration::fromSeconds(out));
}
void Project::move_by(const std::vector<te::AudioClipBase::Ptr>& clips, int half_steps) {
    step("Move by half steps");
    for (const auto& c : clips) c->setPitchChange(float(std::clamp(half_steps, -24, 24)));
}
std::vector<te::Clip*> Project::split(const std::vector<te::Clip*>& clips, double at) {
    std::vector<te::Clip*> made;
    step("Split");
    for (auto* c : clips)
        if (auto* t = c->getClipTrack(); t && c->getPosition().time.reduced(te::TimeDuration::fromSeconds(.001)).contains(at_(to_ms(at))))
            if (auto* n = t->splitClip(*c, at_(to_ms(at)))) made.push_back(n);
    return made;
}
std::vector<te::Clip*> Project::duplicate(const std::vector<te::Clip*>& clips, std::optional<double> by) {
    std::vector<te::Clip*> made;
    if (clips.empty()) return made;
    if (!by) {
        double lo = 1e18, hi = 0;
        for (auto* c : clips) lo = std::min(lo, c->getPosition().getStart().inSeconds()), hi = std::max(hi, c->getPosition().getEnd().inSeconds());
        by = hi - lo;
    }
    step(clips.size() > 1 ? "Duplicate clips" : "Duplicate clip");
    for (auto* c : clips)
        if (auto n = te::duplicateClip(*c)) {
            n->setStart(at_(to_ms(c->getPosition().getStart().inSeconds() + *by)), false, true);
            made.push_back(n.get());
        }
    return made;
}
namespace {
struct ClipBoard {
    struct Item { juce::ValueTree state; juce::File file; double at; int track; };
    std::vector<Item> items;
    int base = 0;
};
ClipBoard& clip_board() {
    static ClipBoard b;
    return b;
}
}  // namespace
void Project::copy_clips(const std::vector<te::Clip*>& clips) {
    if (clips.empty()) return;
    auto& b = clip_board();
    b.items.clear();
    double lo = 1e18;
    int base = 1 << 20;
    const auto index = [](te::Clip* c) {
        auto* t = c->getTrack();
        if (!t) return 0;
        int i = 0;
        for (auto* x : te::getAudioTracks(t->edit)) { if (x == t) return i; ++i; }
        return 0;
    };
    for (auto* c : clips) lo = std::min(lo, c->getPosition().getStart().inSeconds()), base = std::min(base, index(c));
    b.base = base;
    for (auto* c : clips) {
        juce::File f;
        if (auto* a = dynamic_cast<te::AudioClipBase*>(c)) f = a->getSourceFileReference().getFile();
        b.items.push_back({c->state.createCopy(), f, c->getPosition().getStart().inSeconds() - lo, index(c) - base});
    }
}
bool Project::can_paste_clips() { return !clip_board().items.empty(); }
std::vector<te::Clip*> Project::paste_clips(double at, te::AudioTrack* onto) {
    std::vector<te::Clip*> made;
    const auto& b = clip_board();
    if (b.items.empty()) return made;
    const auto ts = tracks();
    const int base = onto ? ts.indexOf(onto) : b.base;
    step(b.items.size() > 1 ? "Paste clips" : "Paste clip");
    for (const auto& it : b.items) {
        const int i = base + it.track;
        if (base < 0 || i < 0 || i >= ts.size()) continue;
        auto s = it.state.createCopy();
        te::EditItemID::remapIDs(s, nullptr, *edit);
        auto* c = ts[i]->insertClipWithState(s);
        if (!c) continue;
        if (refusal(*c, *ts[i]).isNotEmpty()) { c->removeFromParent(); continue; }
        if (auto* a = dynamic_cast<te::AudioClipBase*>(c); a && it.file.existsAsFile())
            a->getSourceFileReference().setToFile(take_in(it.file), te::SourceFileReference::PathStyle::alwaysRelative, false);
        c->setStart(at_(to_ms(at + it.at)), false, true);
        made.push_back(c);
    }
    return made;
}
void Project::remove_clips(const std::vector<te::Clip*>& clips) {
    if (clips.empty()) return;
    step(clips.size() > 1 ? "Remove clips" : "Remove clip");
    for (auto* c : clips) {
        std::erase_if(parts, [&](const Part& p) { return p.clip.get() == c; });
        c->removeFromParent();
    }
}

void Project::changeListenerCallback(juce::ChangeBroadcaster*) {
    waves_ = te::BandlimitedWaveLookupTables::getLookupTables(engine.getDeviceManager().getSampleRate());
    listen_to_keys();
}

void Project::listen_to_keys() {
    if (!keys) return;
    for (auto& in : engine.getDeviceManager().getMidiInDevices()) in->setEnabled(true), in->setMonitorMode(te::InputDevice::MonitorMode::on);
    for (auto* in : edit->getAllInputDevices())  // but not Tracktion's sum of them all: each key would sound twice
        if (in->getInputDevice().isMidi() && in->getInputDevice().getDeviceID() != "all_midi_in" && !in->getTargets().contains(keys->itemID)) {
            [[maybe_unused]] auto ok = in->setTarget(keys->itemID, false, nullptr);
        }
    edit->restartPlayback();
}

juce::File Project::decoded(const std::string& audio_path, const juce::File& folder) {
    const juce::File src(juce::String::fromUTF8(audio_path.c_str()));
    const auto wav = folder.getChildFile(juce::String::toHexString((src.getFullPathName() + juce::String(src.getSize()) + juce::String(src.getLastModificationTime().toMilliseconds())).hashCode64()) + ".wav");
    if (wav.existsAsFile()) return wav;
    const auto x = audio::load_stereo(audio_path, 48000);
    juce::AudioBuffer<float> b(2, int(x.size() / 2));
    for (int i = 0; i < b.getNumSamples(); ++i) b.setSample(0, i, x[std::size_t(2 * i)]), b.setSample(1, i, x[std::size_t(2 * i + 1)]);
    folder.createDirectory();
    const juce::TemporaryFile tmp(wav);  // never half a file
    {
        std::unique_ptr<juce::OutputStream> out = tmp.getFile().createOutputStream();
        if (!out) throw std::runtime_error("can't write to " + folder.getFullPathName().toStdString());
        auto w = juce::WavAudioFormat().createWriterFor(out, juce::AudioFormatWriterOptions{}.withSampleRate(48000).withNumChannels(2).withBitsPerSample(24));
        if (!w || !w->writeFromAudioSampleBuffer(b, 0, b.getNumSamples())) throw std::runtime_error("can't write the recording");
    }
    if (!tmp.overwriteTargetFileWithTemporary()) throw std::runtime_error("can't write the recording");
    return wav;
}

void Project::add_recording(const juce::File& decoded_wav) {
    const auto wav = take_in(decoded_wav);
    recording = edit->insertNewAudioTrack(te::TrackInsertPoint(nullptr, nullptr), nullptr);
    recording->setName("Recording");
    recording->state.setProperty(kIs, "recording", nullptr);
    const te::AudioFile file(engine, wav);
    const auto len = te::TimeDuration::fromSeconds(file.getLength() / rate_);
    auto clip = recording->insertWaveClip("Recording", wav, {{te::TimePosition(), te::TimePosition() + len}, {}}, false);
    clip->setUsesProxy(false);  // stretched as it plays, never made into a file first
    clip->setTimeStretchMode(te::TimeStretcher::rubberbandMelodic);
    clip->getLoopInfo().setBpm(bpm, file.getInfo());
    clip->setAutoTempo(true);
    clip->setSyncType(te::Clip::syncBarsBeats);
    for (auto& p : parts) p.track->setMute(true);  // the recording has them already
    edit->getUndoManager().clearUndoHistory();
}

void Project::set_shift(int half_steps) {
    if (!recording) return;
    for (auto* c : recording->getClips())
        if (auto* a = dynamic_cast<te::AudioClipBase*>(c); a && a->getPitchChange() != float(half_steps)) a->setPitchChange(float(half_steps));
}

void Project::play(std::optional<double> from_sec) {
    if (from_sec) go_to(*from_sec);
    auto& tr = edit->getTransport();
    const auto at = tr.getPosition();
    tr.play(false);
    if (!tr.isPlaying()) tr.play(false);  // on Windows the first one, with the playback context just made, can go unheard
    // Tracktion starts a loop at its start; from before it, it rolls into it, as after a count-in.
    if (tr.looping.get() && at < tr.getLoopRange().getStart())
        if (auto* c = tr.getCurrentPlaybackContext())
            if (auto* ph = c->getNodePlayHead()) {
                const auto s = te::toSamples(at, c->getSampleRate());
                ph->setRollInToLoop(s), ph->setPosition(s), c->postPosition(at);  // in place of the loop's start it posted
            }
}
void Project::sound_from(double song_sec) {
    const auto at = te::TimePosition::fromSeconds(std::max(0.0, song_sec) / rate_);
    bool moved = false;
    const auto start = [&](te::Clip& c) {
        if (std::abs((c.getPosition().getStart() - at).inSeconds()) < 1e-6) return;
        c.setStart(at, true, false), moved = true;  // the same notes and sound in the same place, cut off before
        if (auto* a = dynamic_cast<te::AudioClipBase*>(&c)) a->setFadeIn(te::TimeDuration::fromSeconds(song_sec > 0 ? 0.005 : 0));  // no click
    };
    for (auto& p : parts) start(*p.clip);
    if (recording) for (auto* c : recording->getClips()) start(*c);
    if (moved) edit->getTransport().ensureContextAllocated(true);  // now, not some blocks after play
}
void Project::stop() { edit->getTransport().stop(false, false); }
void Project::go_to(double song_sec) { edit->getTransport().setPosition(te::TimePosition::fromSeconds(song_sec / rate_)); }

double Project::song_time() const {
    // The audio thread goes over to a new speed with its next block; until then its place is in old seconds.
    if (const double since = juce::Time::getMillisecondCounterHiRes() - changed_ms_; playing() && since < 50) return changed_at_ + since / 1000 * rate_;
    auto& tr = edit->getTransport();
    if (auto* c = tr.getCurrentPlaybackContext(); c && tr.isPlaying()) return c->getPosition().inSeconds() * rate_;
    return tr.getPosition().inSeconds() * rate_;
}

void Project::set_speed(double rate) {
    rate = std::clamp(rate, 0.25, 2.0);
    if (rate == rate_) return;
    changed_at_ = song_time();
    changed_ms_ = juce::Time::getMillisecondCounterHiRes();
    // Every tempo by the same factor: a song second is then 1 / rate played seconds wherever it is.
    std::vector<std::pair<te::Clip::Ptr, te::ClipPosition>> fixed;  // those that stay in time: in song seconds still
    for (auto* t : tracks()) for (auto* c : t->getClips()) if (!follows_tempo(*c)) fixed.emplace_back(c, c->getPosition());
    for (auto* t : edit->tempoSequence.getTempos()) t->setBpm(t->getBpm() / rate_ * rate);
    const double f = rate_ / rate;
    using P = te::TimePosition;
    for (auto& [c, at] : fixed)
        c->setPosition({{P::fromSeconds(at.getStart().inSeconds() * f), P::fromSeconds(at.getEnd().inSeconds() * f)}, te::TimeDuration::fromSeconds(at.getOffset().inSeconds() * f)});
    rate_ = rate;
    if (loop_to_ > loop_from_) loop(loop_from_, loop_to_);
    if (!playing()) go_to(changed_at_);
}

void Project::loop(double from_sec, double to_sec) {
    loop_from_ = from_sec, loop_to_ = to_sec;
    auto& tr = edit->getTransport();
    if (to_sec > from_sec) tr.setLoopRange({te::TimePosition::fromSeconds(from_sec / rate_), te::TimePosition::fromSeconds(to_sec / rate_)});
    tr.looping = to_sec > from_sec;
}

}  // namespace f0craft::desk
