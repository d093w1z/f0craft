// A project: a Tracktion Edit, made from a song of the library or empty, with its transport. No window
// here, so that the tests can use it too. Message thread only, but for what says otherwise.
#pragma once

#include "library.hpp"

#include <tracktion_engine/tracktion_engine.h>

#include <future>
#include <map>
#include <memory>
#include <optional>

namespace f0craft::desk {

namespace te = tracktion;

// Tracktion's notes know pitch, time and velocity. What else a note of ours says (the spec never lets
// it be lost) is kept on the same ValueTree, so that copying, undo and saving carry it along.
void put_details(te::MidiNote& n, const umds::Note& from);
// A note as the library has it; start and length from its place in the clip, at `bpm`.
umds::Note note_of(const te::MidiNote& n, double clip_start_beat, double bpm);

struct Behaviour : te::EngineBehaviour {
    bool lengthOfOneBeatDependsOnTimeSignature() override { return false; }  // a song's bpm counts quarters
    bool enableReadAheadForTimeStretchNodes() override { return true; }      // stretching off the audio thread
    bool autoInitialiseDeviceManager() override { return false; }            // the window opens the devices, the tests none
    int getNumberOfCPUsToUseForAudio() override { return 1; }                // a song and its parts need no more
    bool areClipSlotsEnabled() override { return false; }
    bool canScanPluginsOutOfProcess() override { return true; }  // plugins.hpp
    std::optional<std::chrono::milliseconds> getPluginScanTimeout() override { return std::chrono::seconds(30); }
};

class Project : juce::ChangeListener, juce::Timer {
public:
    static std::unique_ptr<Project> empty(te::Engine& e, double bpm = 120);
    static std::unique_ptr<Project> from_song(te::Engine& e, const Song& s);
    ~Project() override;

    // A project is a folder <data>/projects/<name>/: project.f0craft, and audio/ with every sound it uses.
    // Any name gives a folder right there, never one elsewhere.
    static juce::File folder_for(const juce::File& data, const juce::String& name);
    // Null if there is nothing to open. `autosaved`: as it was autosaved, not as it was saved.
    static std::unique_ptr<Project> open(te::Engine& e, const juce::File& folder, bool autosaved = false);
    // The autosave is newer than the saved project: offer it on open.
    static bool newer_autosave(const juce::File& folder);
    // Saved there, and from then on autosaved beside it at most a few seconds after each change.
    bool save_to(const juce::File& folder);
    bool save() { return folder_ != juce::File() && save_to(folder_); }
    juce::File folder() const { return folder_; }

    // The song's recording as a WAV file, decoded as the engine does; made once. Any thread.
    static juce::File decoded(const std::string& audio_path, const juce::File& folder);
    void add_recording(const juce::File& wav);
    // The recording that many half steps higher or lower at the same speed, from the next play. The clicks stay.
    void set_shift(int half_steps);

    juce::Array<te::AudioTrack*> tracks() const { return te::getAudioTracks(*edit); }
    te::AudioTrack::Ptr add_audio_track(const juce::String& name);
    // A track with an instrument and an empty part over the whole song.
    te::AudioTrack::Ptr add_midi_track(const juce::String& name);
    // A track with a part of `t`'s notes, their times from `at_sec`, and what made them. No undo step of its own.
    te::AudioTrack::Ptr add_notes(const juce::String& name, const umds::Track& t, double at_sec);
    // What came of a drop or a dialog: the tracks made, the files that could not be read, and the tempo of a
    // MIDI file. `was_empty`: nothing was on the timeline before.
    struct Imported { std::vector<te::AudioTrack*> tracks; std::vector<juce::String> bad; std::optional<double> bpm; bool was_empty = false; };
    // Audio files become clips (copied into the project) starting at `at_sec`, a MIDI file a track for each
    // channel with notes. One file alone with `onto` goes on that track, any more each on a track of its own.
    Imported add_files(const juce::Array<juce::File>& files, double at_sec, te::AudioTrack* onto = nullptr, const juce::String& step = "Add files");
    void set_bpm(double to);
    // What a track's header does; each is one undo step, a volume drag too (changes of it within a moment join).
    void remove_track(te::AudioTrack& t);
    te::AudioTrack::Ptr duplicate_track(te::AudioTrack& t);
    void rename_track(te::AudioTrack& t, const juce::String& name);
    // To place `to` among the tracks shown (not the keys'), from 0.
    void move_track(te::AudioTrack& t, int to);
    void set_track_colour(te::AudioTrack& t, juce::Colour c);
    void set_mute(te::AudioTrack& t, bool on);
    void set_solo(te::AudioTrack& t, bool on);
    void set_arm(te::AudioTrack& t, bool on);
    // Whether an armed track's input is heard: "off", "on", or "auto" (while recording or stopped).
    void set_monitor(te::AudioTrack& t, const juce::String& mode);
    void set_volume(te::AudioTrack& t, float db);
    void set_pan(te::AudioTrack& t, float pan);  // -1 left, 1 right
    void set_master_volume(float db);

    // The instrument of a MIDI track: a preset of the synth, or a folder of samples named by note
    // (C4.wav, F#3.flac or 60.wav; each plays up to halfway to its neighbours).
    enum class Sound { piano, organ, bass, lead, pad, pluck, strings, reed, plain };  // plain: a part no name fits; not in the menu
    static constexpr int kSounds = 8;
    static const char* sound_name(Sound s);
    static Sound sound_for(const juce::String& part_name);  // a fitting one by the part's name
    struct SampleKey { juce::File file; int key, low, high; };
    static std::vector<SampleKey> sample_map(const juce::File& folder);  // by note, empty if none
    void set_sound(te::AudioTrack& t, Sound s);
    juce::String set_samples(te::AudioTrack& t, const juce::File& folder);  // an error, or empty
    juce::String sound_of(te::AudioTrack& t);  // "Piano", "Samples: folder", or empty
    void set_tone(te::AudioTrack& t, float bright);  // 0 to 1, of the synth
    void set_release(te::AudioTrack& t, float sec);
    float tone_of(te::AudioTrack& t), release_of(te::AudioTrack& t);  // -1 if not a synth
    void set_master_pan(float pan);

    // Effects of a strip (a null track: the master): Tracktion's own, in order, before the volume. Each is one undo step.
    enum class Effect { equaliser, compressor, reverb, delay, chorus };
    static constexpr int kEffects = 5;
    static const char* effect_name(Effect e);
    te::Plugin* add_effect(te::AudioTrack* t, Effect e);
    // A plugin of another maker (plugins.hpp), as one more effect. One that is missing later keeps its place and settings.
    te::Plugin* add_plugin(te::AudioTrack* t, const juce::PluginDescription& d);
    std::vector<te::Plugin*> effects_of(te::AudioTrack* t);  // in order
    void remove_effect(te::Plugin& p);
    void move_effect(te::AudioTrack* t, te::Plugin& p, int to);  // to place `to` among the effects, from 0
    void bypass_effect(te::Plugin& p, bool on);
    void set_effect_param(te::Plugin& p, int index, float value);  // joins changes within a moment

    // Automation of a track: its volume, its pan, then every parameter of its effects. Points in the edit's
    // seconds and the parameter's own values; each call one undo step, from drag_begin to drag_end all are one.
    static std::vector<te::AutomatableParameter*> automatable(te::AudioTrack& t);
    int add_point(te::AutomatableParameter& a, double sec, float value);  // its index
    int move_point(te::AutomatableParameter& a, int index, double sec, float value);  // its new index
    void remove_point(te::AutomatableParameter& a, int index);

    // Tempo and metre: changes at the start of a bar (from 0), in the song's own tempo; the speed is a factor over
    // them all. What comes after keeps its beats: a clip moves with them, but for one set to stay in time.
    struct TempoChange { int bar; double bpm; int num, den; };
    std::vector<TempoChange> tempo_changes() const;  // the first at bar 0
    void set_tempo_change(int bar, double bpm, int num, int den);
    void remove_tempo_change(int bar);  // not the first
    double bar_time(int bar) const;     // in song seconds
    // Whether a clip moves with the beats when the tempo changes, or stays in time.
    static bool follows_tempo(const te::Clip& c) { return c.getSyncType() != te::Clip::syncAbsolute; }
    void set_follows_tempo(te::Clip& c, bool on);
    // Clips. Each call is one undo step; from drag_begin to drag_end all are one. Times in the edit's
    // seconds, to the millisecond.
    void drag_begin(const juce::String& what);
    void drag_end() { dragging_ = false; }
    // Why `c` cannot go onto `t`; empty if it can.
    static juce::String refusal(const te::Clip& c, const te::AudioTrack& t);
    // To start at `at`, onto `to` if one is given. Refused: nothing done, and the reason.
    juce::String move_clip(te::Clip& c, double at, te::AudioTrack* to = nullptr);
    // Its start or end to `at`; what it plays stays where it was, and it holds no more than its sound.
    void trim_start(te::Clip& c, double at);
    void trim_end(te::Clip& c, double at);
    // What it holds now, again and again up to `end`.
    void loop_to(te::Clip& c, double end);
    void set_fades(te::AudioClipBase& c, double in, double out);
    // Half steps higher or lower at the same speed; one undo step.
    void move_by(const std::vector<te::AudioClipBase::Ptr>& clips, int half_steps);
    // The right halves, of those `at` falls in.
    std::vector<te::Clip*> split(const std::vector<te::Clip*>& clips, double at);
    // Copies `by` seconds later; by default right after the last of them.
    std::vector<te::Clip*> duplicate(const std::vector<te::Clip*>& clips, std::optional<double> by = {});
    void remove_clips(const std::vector<te::Clip*>& clips);
    // The clipboard of clips is one for all projects. Pasted from `at`, each on the track as far from `onto` as
    // it was from the first; with no `onto`, on the tracks they came from (by place). A MIDI clip that cannot go
    // on its track is left out.
    static void copy_clips(const std::vector<te::Clip*>& clips);
    static bool can_paste_clips();
    std::vector<te::Clip*> paste_clips(double at, te::AudioTrack* onto = nullptr);

    // Whether the keyboard makes sound, and how loud (dB). The keys still reach whoever listens.
    void hear_keys(bool on, float db);
    void undo() { edit->getUndoManager().undo(); }
    void redo() { edit->getUndoManager().redo(); }
    bool can_undo() const { return edit->getUndoManager().canUndo(); }
    bool can_redo() const { return edit->getUndoManager().canRedo(); }
    // The steps, the nearest first; a step of no name is "Edit".
    juce::StringArray undo_steps() const { return steps(edit->getUndoManager().getUndoDescriptions()); }
    juce::StringArray redo_steps() const { return steps(edit->getUndoManager().getRedoDescriptions()); }

    void play(std::optional<double> from_sec = {});
    // Nothing of the song sounds before `song_sec`: a count-in there is only clicks. 0 for all of it.
    void sound_from(double song_sec);
    void stop();
    bool playing() const { return edit->getTransport().isPlaying(); }
    void go_to(double song_sec);
    // Now, in song seconds whatever the speed.
    double song_time() const;
    double length() const { return length_; }
    // Song seconds per played second; also while playing. A factor over every tempo of the song.
    void set_speed(double rate);
    double speed() const { return rate_; }
    // In song seconds; to <= from turns it off.
    void loop(double from_sec, double to_sec);

    struct Part { te::AudioTrack::Ptr track; te::MidiClip::Ptr clip; juce::String name; };
    std::vector<Part> parts;
    te::AudioTrack::Ptr recording, keys;

    te::Engine& engine;
    std::unique_ptr<te::Edit> edit;
    double bpm = 120;  // of the song at its own speed, where it starts

private:
    static juce::StringArray steps(juce::StringArray s) { for (auto& x : s) if (x.isEmpty()) x = "Edit"; return s; }
    Project(te::Engine& e, double bpm, std::unique_ptr<te::Edit> loaded = {});
    juce::ValueTree snapshot();                  // the edit as it is now, to write on any thread
    juce::File take_in(const juce::File& audio);  // the copy in audio/
    // A part of `t`'s notes, each at beat(its seconds) from the clip's start.
    static void fill(te::MidiClip& clip, const umds::Track& t, const std::function<double(double)>& beat, juce::UndoManager* um);
    void timerCallback() override;               // the autosave
    juce::File folder_;
    std::future<bool> writing_;
    te::BandlimitedWaveLookupTables::Ptr waves_;  // the synth's: 0.2 s to make, and gone with the last song if nobody holds them
    void changeListenerCallback(juce::ChangeBroadcaster*) override;  // a sound card or a keyboard came or went
    void listen_to_keys();
    void instrument(te::AudioTrack& t, float db);
    void ready();
    void step(const juce::String& what) { if (!dragging_) edit->getUndoManager().beginNewTransaction(what); }
    bool dragging_ = false;
    double length_ = 0, rate_ = 1, changed_at_ = 0, changed_ms_ = -1e9, loop_from_ = 0, loop_to_ = 0, changed_volume_ = -1e9;
};

}  // namespace f0craft::desk
