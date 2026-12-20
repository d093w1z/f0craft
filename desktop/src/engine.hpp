// The live engine of f0craft-rt inside the application: the same audio callback, takes, calibration and
// commands (engine-rt/src/session/live_session.hpp), on a thread here instead of behind a socket. It
// hears and clicks through Ears, on Tracktion's sound card; the song plays in Tracktion.
#pragma once

#include "ears.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace f0craft::desk {

struct Harp { int hole = 0; bool draw = false; int bend = 0; bool ambiguous = false, guided = false; };
struct Device { std::string name; std::vector<std::string> ports; };

// What the engine says sixty times a second, and at once when a note starts.
struct Telemetry {
    double sample_rate = 48000, clock = 0;  // clock: seconds
    std::string state = "stopped";          // stopped | count_in | playing
    struct Jam {
        bool loop = false, finished = false;
        double from = 0, to = 0, elapsed = 0, bpm = 0, rate = 1;  // elapsed: song seconds since the region began; below 0 in the count-in
        int pass = 0;
        std::string kind, track_id;  // song | drill
        double song_time() const;
    };
    std::optional<Jam> jam;
    struct Input {
        double at = 0, rms_db = -90, peak_db = -120, hz = 0, midi = 0, cents = 0;
        bool pitched = false, settled = false;
        std::optional<double> song_time;  // when it was played, the round trip taken off
        std::string state = "stable";     // stable | vibrato | bend | bend_hold | transition | unpitched
        std::optional<Harp> harp;
    };
    std::optional<Input> input;
    struct Chord { std::string symbol, root, quality, other; double confidence = 0, other_confidence = 0, at = 0; };
    std::optional<Chord> chord;
    struct Key { int note = 0, velocity = 0; double on = 0; std::optional<double> song_time; bool sustained = false; };
    std::vector<Key> keys;
    double bend_cents = 0;
    bool pedal = false;
    struct Calibration {
        std::string state = "uncalibrated", source, uid, device, error;  // uncalibrated | running | done | failed
        double ms = 0, spread_ms = 0, reported_ms = 0;
        int heard = 0, beeps = 0;
    } calibration;
    int mic = 0, outputs = 0, buffer = 0;
    std::string mic_port, output_port, input_choice, output_choice;
    std::vector<Device> inputs, outputs_found;
    long dropped_audio = 0, dropped_midi = 0, limited = 0;
    bool muted = false;

    std::chrono::steady_clock::time_point received;
    // The jam as it is at this moment, between two reports.
    std::optional<Jam> jam_now() const;
};

class Engine {
public:
    struct Options {
        te::Engine* sound = nullptr;  // whose sound card; it outlives this
        bool silent = false;  // a pretend sound card that hears what it plays, for tests
        std::string takes;    // folder for takes the library hasn't stored yet; "" = in memory
        std::string input, output;  // devices chosen before
        std::function<void()> connected;                   // also after the audio system went away and came back
        std::function<void(nlohmann::json)> result, take;  // all three on the engine's thread
    };
    explicit Engine(Options o);
    ~Engine();

    void send(const std::string& action, nlohmann::json params = nlohmann::json::object());
    std::shared_ptr<const Telemetry> now() const;  // null: the audio system can't be reached
    // Keys pressed since the last call, also those let go again meanwhile, so that each is drawn once.
    std::vector<Telemetry::Key> pressed();
    std::string trouble() const;
    Ears& ears() { return *ears_; }
    void look_at_devices();  // once a second, message thread

private:
    void run();
    Options opt_;
    std::unique_ptr<struct Pretend> card_;
    std::unique_ptr<class SoundCard> sound_card_;
    std::unique_ptr<Ears> ears_;
    mutable std::mutex mu_;
    std::condition_variable wake_;
    std::vector<std::string> commands_;
    std::shared_ptr<const Telemetry> now_;
    std::map<std::pair<double, int>, Telemetry::Key> pressed_;
    std::string trouble_ = "Starting the sound…";
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

}  // namespace f0craft::desk
