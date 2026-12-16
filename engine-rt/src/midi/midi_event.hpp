// One MIDI event on a sample clock, whatever it was captured with.
#pragma once

#include <cstdint>

namespace f0craft::midi {

enum class EventType : std::uint8_t { NoteOn, NoteOff, PitchWheel, Control };

struct MidiEvent {
    std::uint64_t sample_index;  // capture sample clock
    EventType type;
    std::uint8_t channel;
    std::uint8_t note;      // NoteOn/NoteOff; Control: controller number
    std::uint8_t velocity;  // NoteOn/NoteOff (release velocity for NoteOff); Control: value
    std::int16_t bend;      // PitchWheel, -8192..8191
};

}  // namespace f0craft::midi
