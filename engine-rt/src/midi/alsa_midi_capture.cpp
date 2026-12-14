#include "midi/alsa_midi_capture.hpp"

#include <alsa/asoundlib.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>

#include <stdexcept>

namespace f0craft::midi {
namespace {

void check(int err, const char* what) {
    if (err < 0) throw std::runtime_error(std::string(what) + ": " + snd_strerror(err));
}

// ponytail: the stamping clock is the ALSA seq queue's monotonic real-time
// timer (kernel hrtimer), scaled to frames at the nominal sample rate, not the
// interface's sample counter. Fine for this standalone capture tool (no audio
// device involved). The live engine, f0craft-rt, takes MIDI through JACK instead
// and stamps each event with the audio period's frame counter plus its offset.
std::uint64_t to_samples(const snd_seq_real_time_t& t, std::uint32_t sr) noexcept {
    return std::uint64_t(t.tv_sec) * sr + std::uint64_t(t.tv_nsec) * sr / 1'000'000'000u;
}

}  // namespace

AlsaMidiCapture::AlsaMidiCapture(std::uint32_t sample_rate, const char* client_name) : sample_rate_(sample_rate) {
    check(snd_seq_open(&seq_, "default", SND_SEQ_OPEN_DUPLEX, SND_SEQ_NONBLOCK), "snd_seq_open");
    snd_seq_set_client_name(seq_, client_name);
    client_ = snd_seq_client_id(seq_);
    // Headroom for bursts: kernel-side input pool (max 2000 cells) and user-side buffer.
    snd_seq_set_client_pool_input(seq_, 2000);
    snd_seq_set_input_buffer_size(seq_, 2000 * sizeof(snd_seq_event_t));

    queue_id_ = snd_seq_alloc_named_queue(seq_, "f0craft-clock");
    check(queue_id_, "snd_seq_alloc_queue");

    snd_seq_port_info_t* pinfo;
    snd_seq_port_info_alloca(&pinfo);
    snd_seq_port_info_set_name(pinfo, "capture");
    snd_seq_port_info_set_capability(pinfo, SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE);
    snd_seq_port_info_set_type(pinfo, SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION);
    snd_seq_port_info_set_timestamping(pinfo, 1);
    snd_seq_port_info_set_timestamp_real(pinfo, 1);
    snd_seq_port_info_set_timestamp_queue(pinfo, queue_id_);
    check(snd_seq_create_port(seq_, pinfo), "snd_seq_create_port");
    port_ = snd_seq_port_info_get_port(pinfo);
}

AlsaMidiCapture::~AlsaMidiCapture() {
    stop();
    snd_seq_close(seq_);
}

std::vector<SourcePort> AlsaMidiCapture::list_sources() const {
    std::vector<SourcePort> out;
    snd_seq_client_info_t* cinfo;
    snd_seq_port_info_t* pinfo;
    snd_seq_client_info_alloca(&cinfo);
    snd_seq_port_info_alloca(&pinfo);
    snd_seq_client_info_set_client(cinfo, -1);
    while (snd_seq_query_next_client(seq_, cinfo) >= 0) {
        const int c = snd_seq_client_info_get_client(cinfo);
        if (c == SND_SEQ_CLIENT_SYSTEM || c == client_) continue;
        snd_seq_port_info_set_client(pinfo, c);
        snd_seq_port_info_set_port(pinfo, -1);
        while (snd_seq_query_next_port(seq_, pinfo) >= 0) {
            const unsigned caps = snd_seq_port_info_get_capability(pinfo);
            if ((caps & (SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ)) !=
                    (SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ) ||
                (caps & SND_SEQ_PORT_CAP_NO_EXPORT))
                continue;
            out.push_back({c, snd_seq_port_info_get_port(pinfo), snd_seq_client_info_get_name(cinfo),
                           snd_seq_port_info_get_name(pinfo),
                           (snd_seq_port_info_get_type(pinfo) & SND_SEQ_PORT_TYPE_HARDWARE) != 0});
        }
    }
    return out;
}

void AlsaMidiCapture::connect(int client, int port) {
    check(snd_seq_connect_from(seq_, port_, client, port), "snd_seq_connect_from");
}

int AlsaMidiCapture::connect_all_hardware() {
    int n = 0;
    for (const auto& s : list_sources())
        if (s.hardware && s.client_name != "Midi Through") connect(s.client, s.port), ++n;
    return n;
}

std::uint64_t AlsaMidiCapture::now_samples() const {
    snd_seq_queue_status_t* st;
    snd_seq_queue_status_alloca(&st);
    check(snd_seq_get_queue_status(seq_, queue_id_, st), "snd_seq_get_queue_status");
    return to_samples(*snd_seq_queue_status_get_real_time(st), sample_rate_);
}

void AlsaMidiCapture::start() {
    if (thread_.joinable()) return;
    check(snd_seq_start_queue(seq_, queue_id_, nullptr), "snd_seq_start_queue");
    check(snd_seq_drain_output(seq_), "snd_seq_drain_output");
    running_ = true;
    thread_ = std::thread([this] { run(); });
    sched_param sp{};
    sp.sched_priority = 70;
    rt_priority_ = pthread_setschedparam(thread_.native_handle(), SCHED_FIFO, &sp) == 0;
}

void AlsaMidiCapture::stop() {
    running_ = false;
    if (thread_.joinable()) thread_.join();
}

// Capture thread. No allocation, locks, logging or file I/O past this point:
// alsa-lib decodes into its preallocated input buffer and we copy PODs into the SPSC.
void AlsaMidiCapture::run() noexcept {
    pollfd fds[4];
    const int nfds = snd_seq_poll_descriptors(seq_, fds, 4, POLLIN);
    while (running_.load(std::memory_order_relaxed)) {
        if (poll(fds, nfds, 20) <= 0) continue;
        for (;;) {
            snd_seq_event_t* ev = nullptr;
            const int r = snd_seq_event_input(seq_, &ev);
            if (r == -ENOSPC) { overruns_.fetch_add(1, std::memory_order_relaxed); continue; }
            if (r < 0 || !ev) break;  // -EAGAIN: drained

            MidiEvent e{to_samples(ev->time.time, sample_rate_), EventType::NoteOn, 0, 0, 0, 0};
            switch (ev->type) {
                case SND_SEQ_EVENT_NOTEON:
                case SND_SEQ_EVENT_NOTEOFF:
                    e.type = (ev->type == SND_SEQ_EVENT_NOTEOFF || ev->data.note.velocity == 0) ? EventType::NoteOff
                                                                                                  : EventType::NoteOn;
                    e.channel = ev->data.note.channel;
                    e.note = ev->data.note.note;
                    e.velocity = ev->data.note.velocity;
                    break;
                case SND_SEQ_EVENT_PITCHBEND:
                    e.type = EventType::PitchWheel;
                    e.channel = ev->data.control.channel;
                    e.bend = static_cast<std::int16_t>(ev->data.control.value);
                    break;
                case SND_SEQ_EVENT_CONTROLLER:
                    e.type = EventType::Control;
                    e.channel = ev->data.control.channel;
                    e.note = static_cast<std::uint8_t>(ev->data.control.param & 0x7F);
                    e.velocity = static_cast<std::uint8_t>(ev->data.control.value & 0x7F);
                    break;
                default:
                    continue;  // clock, sysex, port announcements: not captured in P1
            }
            if (queue_.push(e)) captured_.fetch_add(1, std::memory_order_relaxed);
            else queue_drops_.fetch_add(1, std::memory_order_relaxed);
        }
    }
}

}  // namespace f0craft::midi
