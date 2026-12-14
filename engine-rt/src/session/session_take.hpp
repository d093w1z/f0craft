// Turns what f0craft-rt heard during a jam into UMDS user_take tracks (spec §3.1 thread 3,
// §3.4). Runs on the IPC thread after the jam stops; never on the audio callback.
//
// Song time: start_sec = loop_start + (sample - origin) / rate, where origin is the master
// sample at which playback reached loop_start, plus the latency compensation for the input
// (the calibrated round trip for the mic). Takes are continuous across loop passes; the
// scorer repeats the reference per pass. Anything played before origin (count-in) is dropped.
#pragma once

#include "audio/jack_engine.hpp"
#include "dsp/richter.hpp"
#include "schema/umds.hpp"

#include <cstdint>
#include <span>
#include <string>

namespace f0craft::session {

// One pitch-tracker frame as the DSP worker publishes it.
struct HarpFrame {
    std::uint64_t sample;  // master clock of the frame centre
    float rms_db, freq_hz, midi_float, confidence, cents;  // cents: relative to the resolved reed position
    bool pitched, resolved, ambiguous;
    std::int8_t hole, bend;
    dsp::Breath breath;
    char state[12];
};

struct Timeline {
    std::uint32_t sample_rate = 48000;
    std::int64_t origin = 0;   // master sample that maps to loop_start (compensation included)
    double loop_start = 0.0;   // seconds
};

umds::Track midi_take(std::span<const audio::MidiEvent> events, std::uint64_t end_sample, const Timeline& tl);

// A note is a run of resolved frames on one hole and breath (a bend gesture stays one note).
// Its pitch is the reed position the frames spend most time on; cents_offset is their median
// offset from it; the contour keeps every 4th frame. Runs shorter than min_frames are dropped.
umds::Track harmonica_take(std::span<const HarpFrame> frames, const Timeline& tl, const std::string& key,
                           std::uint32_t hop = 256, std::size_t min_frames = 10);

}  // namespace f0craft::session
