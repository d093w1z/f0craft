// Experiment 1 virtual loopback stress test.
//
// A second ALSA seq client plays the role of a USB MIDI device and sends a
// synthetic polyphonic performance (NoteOn/NoteOff/velocity/pitch wheel) into
// AlsaMidiCapture. Writes reference.f0c, take.f0c and stats.json to --out.
//
//   scheduled: events are queued on the capture clock at known times, so each
//              captured timestamp can be compared with its intended time (jitter).
//   burst:     everything is sent at once, as fast as the kernel accepts it (drops).
//
// Exit 0 only if no event was lost or altered and (scheduled) jitter < 5 ms.
#include "midi/alsa_midi_capture.hpp"
#include "midi/take_builder.hpp"

#include <alsa/asoundlib.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <random>
#include <thread>

using namespace f0craft::midi;
using nlohmann::json;

namespace {

constexpr std::uint32_t kRate = 48000;
constexpr double kJitterGateMs = 5.0;

struct Planned { std::uint64_t ns; MidiEvent ev; };

std::uint64_t ns_to_samples(std::uint64_t ns) {  // same scaling as the capture stamp
    return (ns / 1'000'000'000u) * kRate + (ns % 1'000'000'000u) * kRate / 1'000'000'000u;
}

// Polyphonic performance: onsets 2-8 ms apart, 10-150 ms durations, all 88
// keys, velocities 1-127, and a pitch-wheel move/return every 20 notes. A key
// is never re-struck while held, so NoteOn/NoteOff pairing is unambiguous.
std::vector<Planned> make_performance(int notes, std::uint64_t t0_ns, unsigned seed) {
    std::mt19937 rng(seed);
    auto uni = [&](int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(rng); };
    std::vector<Planned> out;
    std::array<std::uint64_t, 128> busy_until{};
    std::uint64_t t = t0_ns;
    for (int i = 0; i < notes; ++i) {
        int key;
        do key = uni(21, 108); while (busy_until[key] > t);
        const std::uint64_t dur = std::uint64_t(uni(10'000, 150'000)) * 1000;  // ns; <=150 ms keeps polyphony < 88 keys
        const auto vel = std::uint8_t(uni(1, 127));
        out.push_back({t, {0, EventType::NoteOn, 0, std::uint8_t(key), vel, 0}});
        out.push_back({t + dur, {0, EventType::NoteOff, 0, std::uint8_t(key), std::uint8_t(uni(0, 127)), 0}});
        busy_until[key] = t + dur + 1'000'000;
        if (i % 20 == 10) {
            out.push_back({t + 1'000'000, {0, EventType::PitchWheel, 0, 0, 0, std::int16_t(uni(-8192, 8191))}});
            out.push_back({t + 40'000'000, {0, EventType::PitchWheel, 0, 0, 0, 0}});
        }
        t += std::uint64_t(uni(2'000, 8'000)) * 1000;
    }
    std::stable_sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.ns < b.ns; });
    for (auto& p : out) p.ev.sample_index = ns_to_samples(p.ns);
    return out;
}

bool same_payload(const MidiEvent& a, const MidiEvent& b) {
    return a.type == b.type && a.channel == b.channel && a.note == b.note && a.velocity == b.velocity &&
           a.bend == b.bend;
}

}  // namespace

int main(int argc, char** argv) try {
    std::string mode = "scheduled", out_dir = "out";
    int notes = 1000;
    unsigned seed = 1;
    for (int i = 1; i + 1 < argc; i += 2) {
        if (!std::strcmp(argv[i], "--mode")) mode = argv[i + 1];
        else if (!std::strcmp(argv[i], "--out")) out_dir = argv[i + 1];
        else if (!std::strcmp(argv[i], "--notes")) notes = std::stoi(argv[i + 1]);
        else if (!std::strcmp(argv[i], "--seed")) seed = unsigned(std::stoul(argv[i + 1]));
        else throw std::runtime_error(std::string("unknown argument ") + argv[i]);
    }
    if (mode != "scheduled" && mode != "burst") throw std::runtime_error("--mode is scheduled|burst");
    std::filesystem::create_directories(out_dir);

    auto cap = std::make_unique<AlsaMidiCapture>(kRate, "f0craft-loopback-capture");

    snd_seq_t* tx;
    if (int e = snd_seq_open(&tx, "default", SND_SEQ_OPEN_OUTPUT, 0); e < 0) throw std::runtime_error(snd_strerror(e));
    snd_seq_set_client_name(tx, "f0craft-loopback-device");
    snd_seq_set_client_pool_output(tx, 2000);
    const int tx_port = snd_seq_create_simple_port(tx, "out", SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ,
                                                   SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION);
    if (int e = snd_seq_connect_to(tx, tx_port, cap->client_id(), cap->port_id()); e < 0)
        throw std::runtime_error(std::string("connect: ") + snd_strerror(e));

    cap->start();
    // The capture clock queue is locked to its owner, as in production. The fake
    // device schedules on its own queue; measure that queue's offset from the
    // capture clock (tx read bracketed around the capture read, ~10 us error).
    const int tx_queue = snd_seq_alloc_queue(tx);
    if (tx_queue < 0 || snd_seq_start_queue(tx, tx_queue, nullptr) < 0 || snd_seq_drain_output(tx) < 0)
        throw std::runtime_error("cannot start sender queue");
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    auto tx_now_ns = [&] {
        snd_seq_queue_status_t* st;
        snd_seq_queue_status_alloca(&st);
        snd_seq_get_queue_status(tx, tx_queue, st);
        auto* t = snd_seq_queue_status_get_real_time(st);
        return std::int64_t(t->tv_sec) * 1'000'000'000 + t->tv_nsec;
    };
    const auto before = tx_now_ns();
    const std::int64_t cap_ns = std::int64_t(cap->now_samples()) * 1'000'000'000 / kRate;
    const std::int64_t clock_offset_ns = cap_ns - (before + tx_now_ns()) / 2;  // capture - sender
    const std::uint64_t t0_ns = cap_ns + 300'000'000ull;
    const auto plan = make_performance(notes, t0_ns, seed);

    std::vector<MidiEvent> got;
    got.reserve(plan.size());
    MidiEvent e;
    for (const auto& p : plan) {
        snd_seq_event_t ev;
        snd_seq_ev_clear(&ev);
        snd_seq_ev_set_source(&ev, tx_port);
        snd_seq_ev_set_subs(&ev);
        switch (p.ev.type) {
            case EventType::NoteOn: snd_seq_ev_set_noteon(&ev, p.ev.channel, p.ev.note, p.ev.velocity); break;
            case EventType::NoteOff: snd_seq_ev_set_noteoff(&ev, p.ev.channel, p.ev.note, p.ev.velocity); break;
            case EventType::PitchWheel: snd_seq_ev_set_pitchbend(&ev, p.ev.channel, p.ev.bend); break;
        }
        if (mode == "scheduled") {
            const auto at = std::uint64_t(std::int64_t(p.ns) - clock_offset_ns);
            snd_seq_real_time_t rt{unsigned(at / 1'000'000'000u), unsigned(at % 1'000'000'000u)};
            snd_seq_ev_schedule_real(&ev, tx_queue, 0, &rt);
        } else {
            snd_seq_ev_set_direct(&ev);
        }
        if (int r = snd_seq_event_output(tx, &ev); r < 0) throw std::runtime_error(snd_strerror(r));
        while (cap->events().pop(e)) got.push_back(e);  // consumer keeps draining while we send
    }
    snd_seq_drain_output(tx);

    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds((plan.back().ns - std::min(plan.back().ns, t0_ns)) / 1'000'000 + 3000);
    while (got.size() < plan.size() && std::chrono::steady_clock::now() < deadline) {
        while (cap->events().pop(e)) got.push_back(e);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));  // catch any surplus events
    cap->stop();
    while (cap->events().pop(e)) got.push_back(e);
    snd_seq_close(tx);

    // Event-by-event comparison (ALSA preserves per-source order).
    std::size_t mismatched = 0;
    std::vector<double> dev_ms;
    const std::size_t n = std::min(got.size(), plan.size());
    for (std::size_t i = 0; i < n; ++i) {
        if (!same_payload(got[i], plan[i].ev)) ++mismatched;
        dev_ms.push_back((double(got[i].sample_index) - double(plan[i].ev.sample_index)) * 1000.0 / kRate);
    }
    json timing = nullptr;
    double jitter_ms = 0.0;
    if (mode == "scheduled" && !dev_ms.empty()) {
        auto sorted = dev_ms;
        std::sort(sorted.begin(), sorted.end());
        const double median = sorted[sorted.size() / 2];
        double sum = 0, sq = 0;
        for (double d : dev_ms) sum += d, sq += d * d, jitter_ms = std::max(jitter_ms, std::abs(d - median));
        const double mean = sum / dev_ms.size();
        timing = {{"latency_mean_ms", mean}, {"latency_median_ms", median},
                  {"latency_std_ms", std::sqrt(std::max(0.0, sq / dev_ms.size() - mean * mean))},
                  {"latency_min_ms", sorted.front()}, {"latency_max_ms", sorted.back()},
                  {"jitter_max_abs_dev_ms", jitter_ms}, {"jitter_gate_ms", kJitterGateMs}};
    }

    const std::uint64_t lost = (plan.size() > got.size() ? plan.size() - got.size() : 0);
    const bool pass = got.size() == plan.size() && mismatched == 0 && cap->queue_drops() == 0 && cap->overruns() == 0 &&
                      (mode == "burst" || jitter_ms < kJitterGateMs);
    json stats = {{"mode", mode}, {"notes", notes}, {"seed", seed}, {"sample_rate", kRate},
                  {"sent_events", plan.size()}, {"received_events", got.size()}, {"lost_events", lost},
                  {"mismatched_events", mismatched}, {"queue_drops", cap->queue_drops()},
                  {"kernel_overruns", cap->overruns()}, {"capture_thread_sched_fifo", cap->realtime_priority()},
                  {"timing", timing}, {"pass", pass}};

    // UMDS documents for the Python evaluator. Both share the capture clock origin.
    std::vector<MidiEvent> intended;
    for (const auto& p : plan) intended.push_back(p.ev);
    const std::uint64_t origin = ns_to_samples(t0_ns);
    const std::uint64_t end = std::max(intended.back().sample_index, got.empty() ? 0 : got.back().sample_index) + kRate / 10;
    TakeOptions opt{.sample_rate = kRate, .origin_sample = origin, .end_sample = end};
    auto ref_track = build_take(intended, opt);
    ref_track.track_id = "reference";
    ref_track.role = "melody";
    ref_track.provenance = "algorithmic";
    ref_track.algorithm = "synthetic_loopback";
    for (auto& nt : ref_track.notes) nt.source = "synthetic_loopback";
    auto ref = make_take_document(std::move(ref_track), opt, "loopback reference");
    ref.metadata.source_type = "midi_file";
    auto take = make_take_document(build_take(got, opt), opt, "loopback take");
    take.song_id = ref.song_id;

    std::ofstream(out_dir + "/reference.f0c") << json(ref).dump(2) << '\n';
    std::ofstream(out_dir + "/take.f0c") << json(take).dump(2) << '\n';
    std::ofstream(out_dir + "/stats.json") << stats.dump(2) << '\n';
    std::cout << stats.dump(2) << '\n';
    return pass ? 0 : 1;
} catch (const std::exception& ex) {
    std::cerr << "midi_loopback_stress: " << ex.what() << '\n';
    return 2;
}
