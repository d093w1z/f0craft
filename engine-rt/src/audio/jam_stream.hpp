// What a jam sounds like, made a little ahead of the audio callback by a thread of its own: the
// recording at any speed with its pitch kept (RubberBand), and notes played by a plain synth: a few
// harmonics under a quick attack and a gentle decay. So Play and a change of speed wait for a few blocks, not for the whole song.
#pragma once

#include "rt/spsc_queue.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <thread>
#include <vector>

namespace RubberBand { class RubberBandStretcher; }

namespace f0craft::audio {

struct SynthNote { double midi, start_sec, duration_sec; int velocity; };  // midi: with its cents; times as played

constexpr double kSynthTail = 0.5;  // seconds after the last note

// Notes as sound, any stretch of them, block after block. Not for the audio thread.
class Synth {
public:
    Synth(std::vector<SynthNote> notes, std::uint32_t sample_rate);
    // Adds the frames [at, at + n) to out, interleaved stereo starting `stride` floats apart.
    void add(std::uint64_t at, std::uint32_t n, float* out, std::size_t stride);

private:
    struct Voice {
        std::uint64_t i, len;
        double dur, fade;
        std::array<double, 5> a, b, c;
        std::size_t partials;
    };
    void start(const SynthNote& n, std::uint64_t i);

    std::vector<SynthNote> notes_;  // by start
    double sr_, decay_;
    float gain_ = 0;
    std::uint64_t next_at_ = UINT64_MAX;  // where the voices stand
    std::size_t next_note_ = 0;
    std::vector<Voice> voices_;
};

class JamStream {
public:
    struct Source {
        std::shared_ptr<const std::vector<float>> recording{};  // interleaved stereo at the song's own speed, or null
        std::vector<SynthNote> backing{}, part{};               // in played seconds
        std::uint64_t loop_start = 0, loop_end = 0;           // the region, in played frames
        bool loop = false;
        std::uint64_t from = 0;                               // where in the region it begins
        double rate = 1.0;                                    // song seconds per played second
    };
    JamStream(Source s, std::uint32_t sample_rate);  // throws if it has a speed to change and can't
    ~JamStream();
    JamStream(const JamStream&) = delete;
    JamStream& operator=(const JamStream&) = delete;

    static bool can_stretch() noexcept;
    bool ready() const noexcept { return made_.load(std::memory_order_acquire) >= 16 * kBlock; }  // enough to begin

    struct Frame { float l, r, part_l, part_r; };
    // Audio thread only: frame k since the beginning, k rising. False: it isn't made yet.
    bool read(std::uint64_t k, Frame& out) noexcept {
        while (k >= block_.first + kBlock || !have_) {
            if (!queue_.pop(block_)) return false;
            have_ = true;
        }
        if (k < block_.first) return false;
        out = block_.f[k - block_.first];
        return true;
    }

private:
    static constexpr std::uint32_t kBlock = 256;
    struct Block { std::uint64_t first = 0; std::array<Frame, kBlock> f; };

    void run();
    void record(std::uint64_t k, Block& b);                       // the recording's share of a block
    void song(std::int64_t i, std::uint32_t n, float* l, float* r) const;  // recording frames, i from where it begins

    Source s_;
    std::uint64_t song_start_ = 0, song_len_ = 0, song_from_ = 0;  // the region in the recording's frames
    Synth backing_, part_;
    std::unique_ptr<RubberBand::RubberBandStretcher> stretcher_;
    std::int64_t fed_ = 0;      // recording frames given to it
    std::size_t skip_ = 0;      // frames it makes before the first one that counts
    std::atomic<std::uint64_t> made_{0};
    std::atomic<bool> stop_{false};
    rt::SpscQueue<Block, 128> queue_;  // 0.7 s at 48 kHz
    Block block_{};       // audio thread only
    bool have_ = false;
    std::thread thread_;
};

}  // namespace f0craft::audio
