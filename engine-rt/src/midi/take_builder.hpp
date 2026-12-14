// Turns captured MidiEvents into a UMDS user_take track. Runs off the RT thread.
#pragma once

#include "midi/alsa_midi_capture.hpp"
#include "schema/umds.hpp"

#include <span>

namespace f0craft::midi {

struct TakeOptions {
    std::uint32_t sample_rate = 48000;
    std::uint64_t origin_sample = 0;  // sample index that maps to start_sec = 0
    std::uint64_t end_sample = 0;     // take end; notes still held are closed here
    double bend_range_semitones = 2.0;
    double tuning_a4_hz = 440.0;
    std::string track_id = "user_take";
    std::string instrument = "midi_keyboard";
};

// Pairs NoteOn/NoteOff per (channel, key) in FIFO order. MIDI pitch is exact,
// so cents_offset is 0 and confidence 1; pitch-wheel motion during a note is
// kept in pitch_contour (null when the wheel stayed centred). Notes still held
// at end_sample get confidence 0.5 because their true duration is unknown.
umds::Track build_take(std::span<const MidiEvent> events, const TakeOptions& opt);

umds::Document make_take_document(umds::Track track, const TakeOptions& opt, std::string title);

std::string uuid4();

}  // namespace f0craft::midi
