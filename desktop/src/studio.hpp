// A song of the library as a Tracktion Edit, and what the window does with it. No window here, so that
// the tests can use it too. Message thread only, but for what says otherwise.
#pragma once

#include "library.hpp"

#include <tracktion_engine/tracktion_engine.h>

#include <memory>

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
};

class Studio : juce::ChangeListener {
public:
    explicit Studio(te::Engine& e);
    ~Studio() override;

    void open(const Song& s);  // replaces what was open
    // The song's recording as a WAV file, decoded as the engine does; made once. Any thread.
    static juce::File decoded(const std::string& audio_path, const juce::File& folder);
    void add_recording(const juce::File& wav);

    void play();
    void stop();
    bool playing() const { return edit && edit->getTransport().isPlaying(); }
    void go_to(double song_sec);
    // Now, in song seconds whatever the speed.
    double song_time() const;
    double length() const { return length_; }
    // Song seconds per played second; also while playing.
    void set_speed(double rate);
    double speed() const { return rate_; }

    struct Part { te::AudioTrack::Ptr track; te::MidiClip::Ptr clip; juce::String name; };
    std::vector<Part> parts;
    te::AudioTrack::Ptr recording, keys;

    te::Engine& engine;
    std::unique_ptr<te::Edit> edit;
    double bpm = 120;  // of the song at its own speed

private:
    te::BandlimitedWaveLookupTables::Ptr waves_;  // the synth's: 0.2 s to make, and gone with the last song if nobody holds them
    void changeListenerCallback(juce::ChangeBroadcaster*) override;  // a sound card or a keyboard came or went
    void listen_to_keys();
    void instrument(te::AudioTrack& t, float db);
    double length_ = 0, rate_ = 1, changed_at_ = 0, changed_ms_ = -1e9;
};

}  // namespace f0craft::desk
