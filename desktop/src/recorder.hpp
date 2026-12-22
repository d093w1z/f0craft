// Recording onto the armed tracks: what came in on the microphone and the MIDI keys while the song
// played, in time with it. Ears hands it each period on the sample clock; a thread of its own writes
// the sound as it comes, so that a crash keeps what was played. keep() then puts it on the tracks: a
// take for each pass of a loop, the last one heard. An armed MIDI track that got no keys is written from
// the sound.
#pragma once

#include "project.hpp"
#include "rt/spsc_queue.hpp"

#include <atomic>

namespace f0craft::desk {

// The notes in a recorded sound, cut with the whole of it in view (session::pitched_take): seconds from its
// start, each with its confidence, source, cents and pitch curve.
umds::Track listen(const float* x, std::size_t n, double rate);

class Recorder : juce::Thread {
public:
    struct Setup {
        juce::File wav, mid;            // written as they grow; an empty wav: no sound is kept
        double rate = 48000;
        std::int64_t round_trip = 0;    // samples from a sound going out to its coming back in: taken off the sound
        std::int64_t out_latency = 0;   // samples from a sound made to its being heard: taken off the keys
        double from = 0;                // edit seconds: nothing before is kept (the count-in)
        double loop_from = 0, loop_to = 0;  // loop_to > loop_from: only between them, a take for each pass
        bool notes = false;             // the notes in the sound are cut as it comes, for show()
    };
    explicit Recorder(Setup s);
    ~Recorder() override;

    // Audio thread. `settled`: the transport plays on from `at` (a timeline sample) at master sample t0.
    void period(std::uint64_t t0, const float* in, int n, bool settled, std::int64_t at) noexcept;
    void key(std::uint64_t at, std::uint8_t status, std::uint8_t d1, std::uint8_t d2) noexcept;
    void lost() noexcept { lost_ = true; }  // the sound card went away

    // Why it stopped by itself (a full disk, a lost sound card); empty while it goes on.
    juce::String trouble() const;
    // After Ears has let go: what was recorded goes onto the armed tracks, a clip for each take, as one
    // undo step. The clips made.
    std::vector<te::Clip*> keep(Project& p);
    // Message thread, while it goes on: the notes heard so far, on the first armed MIDI track that has no
    // other clip and got no keys, in a clip of their own that keep() replaces. True if they changed.
    bool show(Project& p);

private:
    struct Hearing;
    std::unique_ptr<Hearing> hearing_;  // the writer thread cuts, show() reads
    std::atomic<bool> keyed_{false};
    te::Clip::Ptr shown_;
    std::size_t shown_frames_ = 0;
    bool showed_ = false;  // the record transaction began in show()

    void run() override;
    bool drain();  // writer thread: false once the disk refuses
    struct Key { std::uint64_t at; std::uint8_t status, d1, d2; };
    struct Span { std::int64_t from, to; int pass; };  // unwrapped timeline samples
    std::vector<Span> spans(std::int64_t first, std::int64_t length) const;
    std::int64_t place(std::int64_t unwrapped, int pass) const;

    Setup s_;
    std::unique_ptr<juce::AudioFormatWriter> writer_;
    juce::AbstractFifo fifo_;
    std::vector<float> ring_, out_;
    rt::SpscQueue<Key, 1024> keys_;
    std::vector<Key> heard_;  // writer thread, then keep()
    std::atomic<bool> started_{false}, lost_{false}, full_{false}, overrun_{false}, done_{false};
    std::uint64_t s0_ = 0;     // master sample of the first one kept
    std::int64_t p0_ = 0;      // where the transport played then
    std::atomic<std::int64_t> length_{0};  // samples since
    bool wrote_keys_ = false;
};

// A New recording's project: a sound track and a notes track, both armed, the click on at `bpm`. Saved at
// once in `projects` as "Recording <date and time>", so that the sound is written in its folder.
std::unique_ptr<Project> recording_project(te::Engine& e, double bpm, const juce::File& projects);
// Once Ears let go of a New recording: it goes onto the tracks, the click goes off, the project is saved.
// The clip of its notes, if any.
te::MidiClip* keep_recording_project(Project& p, Recorder& r);

}  // namespace f0craft::desk
