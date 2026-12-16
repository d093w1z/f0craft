// The live session on top of an EngineCore, whatever the platform: pitch and chord tracking,
// calibration, recording takes, and the JSON protocol of spec §4.1 that the interfaces speak.
//
// It owns the DSP worker thread: pitch tracking + pitch-state classification on the mic stream (+
// Richter hole mapping when the instrument is a harmonica), chords, and the loopback latency
// calibrator. Everything else runs on the thread that calls command() and tick(), always the same one.
#pragma once

#include "audio/engine_core.hpp"

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace f0craft::session {

class LiveSession {
public:
    struct Options {
        std::string instrument = "harmonica";  // keyboard | guitar | harmonica | voice | melodic | chords
        std::string key = "C";                 // harmonica key
        std::string takes;                     // folder for takes not stored yet; "" = in memory only
    };
    using Send = std::function<void(const std::string& json)>;  // telemetry, replies and takes, as JSON
    // An audio file as interleaved stereo at the given rate; throws if it can't be read.
    using Load = std::function<std::vector<float>(const std::string& path, std::uint32_t sample_rate)>;

    LiveSession(audio::EngineCore& eng, const Options& opt, Send send, Load load);
    ~LiveSession();
    LiveSession(const LiveSession&) = delete;
    LiveSession& operator=(const LiveSession&) = delete;

    void command(std::string_view json);
    // Call every millisecond or so: drains the engine's queues, rewires devices once a second and
    // sends telemetry at 60 Hz, sooner for a note. Telemetry is only made while someone is listening.
    void tick(bool listening);
    void finish();  // hand in the take of a jam still running, before shutting down

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace f0craft::session
