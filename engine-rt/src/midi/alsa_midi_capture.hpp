// Headless USB MIDI capture over the ALSA sequencer (works under PipeWire's
// ALSA seq bridge). Events are stamped in the kernel on arrival and pushed into
// a lock-free SPSC queue by a dedicated capture thread.
#pragma once

#include "rt/spsc_queue.hpp"

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

typedef struct _snd_seq snd_seq_t;

namespace f0craft::midi {

enum class EventType : std::uint8_t { NoteOn, NoteOff, PitchWheel, Control };

struct MidiEvent {
    std::uint64_t sample_index;  // capture sample clock, see AlsaMidiCapture
    EventType type;
    std::uint8_t channel;
    std::uint8_t note;      // NoteOn/NoteOff; Control: controller number
    std::uint8_t velocity;  // NoteOn/NoteOff (release velocity for NoteOff); Control: value
    std::int16_t bend;      // PitchWheel, -8192..8191
};

struct SourcePort {
    int client, port;
    std::string client_name, port_name;
    bool hardware;  // kernel-driven device port (USB MIDI etc.)
};

class AlsaMidiCapture {
public:
    static constexpr std::size_t kQueueCapacity = 1 << 16;
    using Queue = rt::SpscQueue<MidiEvent, kQueueCapacity>;

    explicit AlsaMidiCapture(std::uint32_t sample_rate = 48000, const char* client_name = "f0craft-rt");
    ~AlsaMidiCapture();
    AlsaMidiCapture(const AlsaMidiCapture&) = delete;
    AlsaMidiCapture& operator=(const AlsaMidiCapture&) = delete;

    // Readable ports of other clients (excludes System and ourselves).
    std::vector<SourcePort> list_sources() const;
    void connect(int client, int port);
    // Subscribes every hardware source; returns how many were connected.
    int connect_all_hardware();

    void start();  // starts the stamping queue and the capture thread
    void stop();

    Queue& events() noexcept { return queue_; }
    std::uint64_t now_samples() const;  // current capture sample clock
    std::uint32_t sample_rate() const noexcept { return sample_rate_; }

    // Lost events: SPSC full drops + kernel input overruns (count unknown per overrun).
    std::uint64_t queue_drops() const noexcept { return queue_drops_.load(std::memory_order_relaxed); }
    std::uint64_t overruns() const noexcept { return overruns_.load(std::memory_order_relaxed); }
    std::uint64_t captured() const noexcept { return captured_.load(std::memory_order_relaxed); }
    bool realtime_priority() const noexcept { return rt_priority_; }

    int client_id() const noexcept { return client_; }
    int port_id() const noexcept { return port_; }
    int queue_id() const noexcept { return queue_id_; }

private:
    void run() noexcept;

    snd_seq_t* seq_ = nullptr;
    int client_ = -1, port_ = -1, queue_id_ = -1;
    std::uint32_t sample_rate_;
    std::atomic<bool> running_{false};
    std::atomic<std::uint64_t> queue_drops_{0}, overruns_{0}, captured_{0};
    bool rt_priority_ = false;
    std::thread thread_;
    Queue queue_;
};

}  // namespace f0craft::midi
