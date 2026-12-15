// Chords from the mic: which chord a strummed guitar or a piano is sounding.
//
// Every 2048 samples the last 8192 are explained as a sum of notes, each with its overtones
// (non-negative KL decomposition on the magnitude spectrum, as NNLS chroma does): the overtones
// of a C major chord hold a Bb and a D, and read as plain chroma they look like a C9. The notes
// are folded to pitch classes and compared with the shapes of 9 chord qualities on 12 roots.
// Frames carry a probability for every chord, so the live label and the take can each be
// decoded from them in their own way.
//
// Runs on the DSP worker thread: process() does not allocate or lock.
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace f0craft::dsp {

struct ChordQuality {
    const char* suffix;    // of the symbol: "m7"
    const char* quality;   // UMDS: "min7"
    std::array<int, 4> tones;  // semitones above the root, -1 = none
};
inline constexpr std::array<ChordQuality, 9> kChordQualities{{
    {"", "maj", {0, 4, 7, -1}}, {"m", "min", {0, 3, 7, -1}}, {"7", "7", {0, 4, 7, 10}},
    {"maj7", "maj7", {0, 4, 7, 11}}, {"m7", "min7", {0, 3, 7, 10}}, {"sus4", "sus4", {0, 5, 7, -1}},
    {"sus2", "sus2", {0, 2, 7, -1}}, {"dim", "dim", {0, 3, 6, -1}}, {"aug", "aug", {0, 4, 8, -1}},
}};
inline constexpr int kChords = 12 * int(kChordQualities.size());  // chord = quality * 12 + root
inline constexpr int kNoChord = kChords;
inline constexpr int kChordStates = kChords + 1;

std::string chord_root(int chord);    // "C#"
std::string chord_symbol(int chord);  // "C#m7"; "N" for no chord

struct ChordConfig {
    std::uint32_t sample_rate = 48000;
    float gate_dbfs = -50.0f;      // quieter than this is no chord
    float tuning_a4_hz = 440.0f;
};

struct ChordFrame {
    std::uint64_t sample_index;  // centre of the analysis frame
    float rms_db;
    std::array<float, kChordStates> p;  // probability of each chord, and of none; sums to 1
};

class ChordTracker {
public:
    static constexpr std::uint32_t kFrame = 8192, kHop = 2048;
    explicit ChordTracker(ChordConfig cfg = {});
    ~ChordTracker();
    ChordTracker(const ChordTracker&) = delete;
    ChordTracker& operator=(const ChordTracker&) = delete;

    // Feeds samples one at a time; true when a frame came out (every kHop samples).
    bool process(float x, ChordFrame& out) noexcept;

    // The last frame folded to pitch classes, C first, strongest = 1. For tests.
    const std::array<float, 12>& chroma() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// The chord right now, from the frames so far: changes only when the evidence for another has
// outweighed the cost of a change.
class LiveChord {
public:
    void push(const ChordFrame& f) noexcept;
    void reset() noexcept { *this = {}; }
    int chord() const noexcept { return best_; }
    // Mean probability of the chord over the last ~0.3 s.
    float confidence() const noexcept { return smooth_[std::size_t(best_)]; }
    int alternative() const noexcept;  // the runner-up
    float probability(int chord) const noexcept { return smooth_[std::size_t(chord)]; }

private:
    std::array<float, kChordStates> score_{}, smooth_{};
    int best_ = kNoChord;
};

struct ChordSpan {
    std::uint64_t start, end;  // samples
    int chord, alternative;
    float confidence, alternative_confidence;  // mean probabilities over the span
};
// The chords in a whole take, by Viterbi over every frame; silences and unclear stretches are
// left out. Allocates: not for the DSP thread.
std::vector<ChordSpan> chord_spans(std::span<const ChordFrame> frames);

}  // namespace f0craft::dsp
