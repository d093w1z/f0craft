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
    double bend_range_semitones = 2.0;  // until an RPN 0 sets a channel's range
    double tuning_a4_hz = 440.0;
    std::string track_id = "user_take";
    std::string instrument = "midi_keyboard";
};

// Pairs NoteOn/NoteOff per (channel, key). MIDI pitch is exact, so
// cents_offset is 0 and confidence 1; pitch-wheel motion during a note is kept
// in pitch_contour (null when the wheel stayed centred). A note whose NoteOff
// never arrived gets confidence 0.5, since its true duration is unknown: one
// re-struck while still held (closed at the new strike) or still held at end_sample.
// Sustain (CC64 >= 64) holds a released key on until the pedal lifts or the key
// is struck again; RPN 0 (CC101/100 = 0, then CC6 semitones, CC38 cents) sets
// the channel's pitch-wheel range.
umds::Track build_take(std::span<const MidiEvent> events, const TakeOptions& opt);

umds::Document make_take_document(umds::Track track, const TakeOptions& opt, std::string title);

std::string uuid4();

}  // namespace f0craft::midi
