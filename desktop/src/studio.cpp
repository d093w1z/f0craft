#include "studio.hpp"

#include "audio/load_stereo.hpp"

#include <nlohmann/json.hpp>

namespace f0craft::desk {

namespace {
using nlohmann::json;
const juce::Identifier kId("f0_id"), kCents("f0_cents"), kConfidence("f0_confidence"), kSource("f0_source"), kCurve("f0_curve"), kMeta("f0_meta"),
    kNoVelocity("f0_no_velocity"), kAlgorithm("f0_algorithm"), kProvenance("f0_provenance"), kTrack("f0_track"), kRole("f0_role");
}  // namespace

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

Studio::Studio(te::Engine& e) : engine(e) { engine.getDeviceManager().addChangeListener(this); }

Studio::~Studio() {
    engine.getDeviceManager().removeChangeListener(this);
    if (edit) edit->getTransport().stop(false, true);
    parts.clear(), recording = nullptr, keys = nullptr;
}

void Studio::instrument(te::AudioTrack& t, float db) {
    auto p = edit->getPluginCache().createNewPlugin(te::FourOscPlugin::xmlTypeName, {});
    t.pluginList.insertPlugin(p, 0, nullptr);
    if (auto* v = t.getVolumePlugin()) v->setVolumeDb(db);
}

void Studio::open(const Song& s) {
    if (edit) edit->getTransport().stop(false, true);
    parts.clear(), recording = nullptr, keys = nullptr;
    edit = te::Edit::createEdit({.engine = engine, .editState = te::createEmptyEdit(engine), .editProjectItemID = {}});
    rate_ = 1;
    const auto& g = s.doc.global_analysis;
    bpm = g.tempo ? g.tempo->bpm : 120.0;
    auto& tempo = edit->tempoSequence;
    tempo.getTempo(0)->setBpm(bpm);
    if (g.time_signature) tempo.getTimeSig(0)->setStringTimeSig(juce::String(g.time_signature->numerator) + "/" + juce::String(g.time_signature->denominator));
    length_ = s.doc.metadata.duration_sec;
    for (const auto& t : s.doc.tracks)
        for (const auto& n : t.notes) length_ = std::max(length_, n.start_sec + n.duration_sec);

    for (const auto& t : s.doc.tracks) {
        if (t.notes.empty()) continue;
        auto track = edit->insertNewAudioTrack(te::TrackInsertPoint::getEndOfTracks(*edit), nullptr);
        auto name = juce::String(t.instrument).replaceCharacter('_', ' ');  // as the web Studio says it
        if (t.algorithm == "htdemucs+pyin") name << " (pitch tracker)";
        else if (t.provenance == "human_verified") name << " (checked)";
        name = name.substring(0, 1).toUpperCase() + name.substring(1);
        track->setName(name);
        instrument(*track, -12);
        auto clip = track->insertMIDIClip(juce::String(t.track_id), {te::TimePosition(), te::TimePosition::fromSeconds(length_ + 1)}, nullptr);
        clip->state.setProperty(kTrack, juce::String(t.track_id), nullptr);
        clip->state.setProperty(kRole, juce::String(t.role), nullptr);
        clip->state.setProperty(kProvenance, juce::String(t.provenance), nullptr);
        if (t.algorithm) clip->state.setProperty(kAlgorithm, juce::String(*t.algorithm), nullptr);
        auto& list = clip->getSequence();
        for (const auto& n : t.notes) {
            auto tree = te::createValueTree(te::IDs::NOTE, te::IDs::p, n.pitch_midi, te::IDs::b, n.start_sec * bpm / 60, te::IDs::l, n.duration_sec * bpm / 60,
                                            te::IDs::v, n.velocity.value_or(90), te::IDs::c, 0);
            te::MidiNote note(tree);
            put_details(note, n);
            list.state.addChild(tree, -1, nullptr);
        }
        parts.push_back({track, clip, name});
    }
    keys = edit->insertNewAudioTrack(te::TrackInsertPoint::getEndOfTracks(*edit), nullptr);
    keys->setName("Keys");
    instrument(*keys, -6);
    edit->getUndoManager().clearUndoHistory();
    edit->getTransport().ensureContextAllocated();
    listen_to_keys();
}

void Studio::changeListenerCallback(juce::ChangeBroadcaster*) {
    waves_ = te::BandlimitedWaveLookupTables::getLookupTables(engine.getDeviceManager().getSampleRate());
    listen_to_keys();
}

void Studio::listen_to_keys() {
    if (!edit || !keys) return;
    for (auto& in : engine.getDeviceManager().getMidiInDevices()) in->setEnabled(true), in->setMonitorMode(te::InputDevice::MonitorMode::on);
    for (auto* in : edit->getAllInputDevices())  // but not Tracktion's sum of them all: each key would sound twice
        if (in->getInputDevice().isMidi() && in->getInputDevice().getDeviceID() != "all_midi_in" && !in->getTargets().contains(keys->itemID)) {
            [[maybe_unused]] auto ok = in->setTarget(keys->itemID, false, nullptr);
        }
    edit->restartPlayback();
}

juce::File Studio::decoded(const std::string& audio_path, const juce::File& folder) {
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

void Studio::add_recording(const juce::File& wav) {
    recording = edit->insertNewAudioTrack(te::TrackInsertPoint(nullptr, nullptr), nullptr);
    recording->setName("Recording");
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

void Studio::play() {
    if (edit) edit->getTransport().play(false);
}
void Studio::stop() {
    if (edit) edit->getTransport().stop(false, false);
}
void Studio::go_to(double song_sec) {
    if (edit) edit->getTransport().setPosition(te::TimePosition::fromSeconds(song_sec / rate_));
}
double Studio::song_time() const {
    if (!edit) return 0;
    // The audio thread goes over to a new speed with its next block; until then its place is in old seconds.
    if (const double since = juce::Time::getMillisecondCounterHiRes() - changed_ms_; playing() && since < 50) return changed_at_ + since / 1000 * rate_;
    auto& tr = edit->getTransport();
    if (auto* c = tr.getCurrentPlaybackContext(); c && tr.isPlaying()) return c->getPosition().inSeconds() * rate_;
    return tr.getPosition().inSeconds() * rate_;
}

void Studio::set_speed(double rate) {
    rate = std::clamp(rate, 0.25, 2.0);
    if (!edit || rate == rate_) return;
    changed_at_ = song_time();
    changed_ms_ = juce::Time::getMillisecondCounterHiRes();
    rate_ = rate;
    edit->tempoSequence.getTempo(0)->setBpm(bpm * rate);
    if (!playing()) go_to(changed_at_);
}

}  // namespace f0craft::desk
