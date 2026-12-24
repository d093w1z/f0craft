// Turns what f0craft-rt heard during a jam into UMDS user_take tracks (spec §3.1 thread 3,
// §3.4). Runs on the IPC thread after the jam stops; never on the audio callback.
//
// Song time: start_sec = loop_start + (sample - origin) / rate, where origin is the master
// sample at which playback reached loop_start, plus the latency compensation for the input
// (the calibrated round trip for the mic). Takes are continuous across loop passes; the
// scorer repeats the reference per pass. Anything played before origin (count-in) is dropped.
#pragma once

#include "audio/engine_core.hpp"
#include "dsp/chord_tracker.hpp"
#include "dsp/pitch_tracker.hpp"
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
    bool guided;  // resolved to the tab position the part expects here (guided resolution)
    std::int8_t hole, bend;
    dsp::Breath breath;
    char state[12];
    dsp::BandLevels bands_db;  // voice only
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
// On the chromatic, pushing or letting go of the slide starts a new note.
umds::Track harmonica_take(std::span<const HarpFrame> frames, const Timeline& tl, const std::string& key,
                           std::uint32_t hop = 256, std::size_t min_frames = 10,
                           dsp::Layout layout = dsp::Layout::Richter);

// Any single-note instrument heard by the mic (guitar lines, voice, violin, ...). A note is a
// run of pitched frames near one semitone; a new note starts when the pitch stays more than
// 0.7 semitone away for 3 frames (a vibrato or a scoop doesn't split it), when the level jumps
// 6 dB within 4 frames (a re-attack of the same note), or after a gap. Pitch is the run's median
// semitone; cents_offset the median offset from it, within ±50.
umds::Track pitched_take(std::span<const HarpFrame> frames, const Timeline& tl, const std::string& instrument,
                         std::uint32_t hop = 256, std::size_t min_frames = 10);

// Singing. Cut with the whole take in view, as slides, scoops and repeated notes can't be told
// apart frame by frame: the frames are laid on semitones with a cost for each change, so a wobble
// or a slide is no note of its own; a held pitch is cut where a new syllable starts, which shows
// as the sound brightening; and a short note leading up into the next is its scoop.
// `frames` without a break, pitched or not, from a tracker with cfg.timbre.
umds::Track sung_take(std::span<const HarpFrame> frames, const Timeline& tl, const std::string& instrument,
                      std::uint32_t hop = 256);

// Chords heard by the mic (dsp/chord_tracker.hpp): no notes, only the chord lane. A chord already
// sounding when the song starts begins with it. Confidence is the chord's mean probability over
// its span; the runner-up is kept as the alternative.
umds::Track chord_take(std::span<const dsp::ChordFrame> frames, const Timeline& tl);

// A take recorded while the song played at `rate` (0.5 = half speed), timed in played seconds,
// moved onto the song's timeline: every time and duration is multiplied by rate.
void to_song_time(umds::Track& take, double rate);

}  // namespace f0craft::session
