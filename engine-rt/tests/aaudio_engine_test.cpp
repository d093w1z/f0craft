// AAudioEngine against a pretend phone: every mic sample carries its own number, so where the engine
// puts it on the master clock shows whether the mic stays lined up with what is played.
#include "audio/aaudio_engine.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>
#include <vector>

using namespace f0craft::audio;

struct AAudioStreamBuilder { int dir; DataCallback data; ErrorCallback error; void *self, *self2; };
struct AAudioStream { AAudioStreamBuilder b; std::int64_t written = 0, read = 0; };

namespace {
AAudioStreamBuilder builder;
AAudioStream *mic, *speaker;
constexpr std::int64_t kTrip = 960;  // the pretend device's round trip: a sample played is recorded 20 ms later
struct Midi { std::int64_t ns; std::vector<std::uint8_t> bytes; };
std::deque<Midi> keys;
bool mic_timed = true;
int dropouts = 0;

std::int64_t now_ns() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return std::int64_t(ts.tv_sec) * 1'000'000'000 + ts.tv_nsec;
}

void play(std::int32_t n) {
    std::vector<float> out(std::size_t(n) * 2);
    speaker->b.data(speaker, speaker->b.self, out.data(), n);
    speaker->written += n;
}

// Master sample minus mic sample, for everything the engine has heard since the last call.
std::vector<std::int64_t> offsets(EngineCore& e) {
    std::vector<std::int64_t> out;
    static std::uint64_t placed = 0;
    for (InputBlock b; e.input.pop(b);) {
        assert(b.first_sample >= placed);  // nothing is placed twice
        placed = b.first_sample + b.n;
        for (std::uint32_t i = 0; i < b.n; ++i)
            if (b.s[i] > 0) {  // the number is modulo 32768: take the one nearest to what has been read
                const auto low = std::int64_t(std::lround(b.s[i] * 32768 / 8));
                const auto at = mic->read - ((mic->read - low) % 32768 + 32768) % 32768;
                out.push_back(std::int64_t(b.first_sample + i) - at);
            }
    }
    return out;
}

// Periods of 192, the mic's delivery a little early or late. `rate`: how much faster its clock runs.
std::vector<std::int64_t> run(AAudioEngine& e, int periods, double rate = 1) {
    std::vector<std::int64_t> all;
    double owed = 0;
    for (int i = 0; i < periods; ++i) {
        owed += 192 * rate;
        const auto k = std::int64_t(owed) - (i % 3 == 1 ? 60 : 0);
        mic->written += k, owed -= double(k);
        play(192);
        for (auto o : offsets(e)) all.push_back(o);
    }
    mic->written += std::int64_t(owed);
    return all;
}
std::int64_t spread(const std::vector<std::int64_t>& v) { return *std::max_element(v.begin(), v.end()) - *std::min_element(v.begin(), v.end()); }
}  // namespace

aaudio_result_t AAudio_createStreamBuilder(AAudioStreamBuilder** b) { return builder = {}, *b = &builder, AAUDIO_OK; }
void AAudioStreamBuilder_setDirection(AAudioStreamBuilder* b, int d) { b->dir = d; }
void AAudioStreamBuilder_setDataCallback(AAudioStreamBuilder* b, DataCallback f, void* self) { b->data = f, b->self = self; }
void AAudioStreamBuilder_setErrorCallback(AAudioStreamBuilder* b, ErrorCallback f, void* self) { b->error = f, b->self2 = self; }
aaudio_result_t AAudioStreamBuilder_openStream(AAudioStreamBuilder* b, AAudioStream** s) {
    static std::deque<AAudioStream> streams;
    *s = &streams.emplace_back(AAudioStream{*b});
    (b->dir == AAUDIO_DIRECTION_INPUT ? mic : speaker) = *s;
    return AAUDIO_OK;
}
std::int64_t AAudioStream_getFramesWritten(AAudioStream* s) { return s->written; }
int AAudioStream_getXRunCount(AAudioStream* s) { return s == speaker ? dropouts : 0; }
std::int64_t AAudioStream_getFramesRead(AAudioStream* s) { return s->read; }
aaudio_result_t AAudioStream_read(AAudioStream* s, void* data, std::int32_t n, std::int64_t) {
    const auto k = std::int32_t(std::min<std::int64_t>(n, s->written - s->read));
    for (std::int32_t i = 0; i < k; ++i) static_cast<std::int16_t*>(data)[i] = std::int16_t(++s->read % 32768);
    return k;
}
aaudio_result_t AAudioStream_getTimestamp(AAudioStream* s, int, std::int64_t* frame, std::int64_t* ns) {
    if (s == mic && !mic_timed) return -1;
    *ns = now_ns();
    *frame = s == speaker ? s->written - kTrip / 2 : s->written + kTrip / 2 - 192;  // one half of the trip on each side
    return AAUDIO_OK;
}
ssize_t AMidiOutputPort_receive(const AMidiOutputPort*, std::int32_t* op, std::uint8_t* buf, std::size_t, std::size_t* size, std::int64_t* ns) {
    if (keys.empty()) return 0;
    *op = AMIDI_OPCODE_DATA, *size = keys.front().bytes.size(), *ns = keys.front().ns;
    std::memcpy(buf, keys.front().bytes.data(), *size);
    return keys.pop_front(), 1;
}

int main() {
    AAudioEngine e;
    mic->written = 5000;  // piled up before the first period
    run(e, 250);
    const auto steady = run(e, 500);
    assert(steady.size() >= 500 * 192 - 63 && spread(steady) == 0);  // all but the samples numbered 0, and 60 still to come
    const auto home = steady[0];
    assert(e.lost_samples() == 0 && e.input_drops() == 0);
    assert(e.clock() == 750 * 192);

    // The speaker missed ten periods, and both clocks went on: the mic stays in line at once.
    speaker->written += 1920, mic->written += 1920;
    const auto after = run(e, 10);
    assert(spread(after) == 0 && after[0] == home && e.lost_samples() == 1920 && e.clock() == 760 * 192 + 1920);

    // A dropout the counter doesn't show is counted once.
    dropouts = 1;
    run(e, 10);
    assert(e.lost_samples() == 1920 + 192);

    // The mic delivers nothing for three periods, then all of it: late, but all there and in its place.
    const auto heard = mic->read;
    play(192), play(192), play(192);
    mic->written += 3 * 192;
    const auto late = run(e, 500);
    assert(std::int64_t(late.size()) >= mic->read - heard - 4 && spread(late) == 0 && late[0] == home);
    assert(e.lost_samples() == 1920 + 192);

    // The other way round: the engine is called late, and then catches up. Seen on a real phone.
    mic->written += 5 * 192;
    for (int i = 0; i < 5; ++i) play(192);
    const auto caught_up = run(e, 1000);
    assert(spread(caught_up) == 0 && caught_up[0] == home && e.lost_samples() == 1920 + 192);

    // The speaker stops for 20 ms without a word, so the mic is ahead for good: back in line in a few seconds.
    mic->written += 960;
    run(e, 2000);
    const auto again = run(e, 100);
    assert(spread(again) == 0 && std::abs(again[0] - (home - 960)) <= 150);

    // A USB mic whose clock is 100 ppm faster or slower than the speaker's, for two minutes each: what is
    // waiting stays bounded, and few samples are lost to keep it so.
    for (const double rate : {1.0001, 0.9999}) {
        const auto lost = e.lost_samples();
        for (int s = 0; s < 120; ++s) run(e, 250, rate);
        assert(mic->written - mic->read <= 3 * 192);
        std::printf("clock off by %+.0f ppm: %llu samples lost in two minutes\n", (rate - 1) * 1e6, static_cast<unsigned long long>(e.lost_samples() - lost));
        assert(e.lost_samples() > lost && e.lost_samples() - lost < 1000);
    }
    run(e, 500);

    // Where sounds are in time: the system's half trips add up, and a key is put where it went down.
    e.reconnect();
    const double trip = double(e.reported_capture_latency() + e.reported_playback_latency());
    assert(std::abs(trip - double(kTrip - 192)) < 200);  // the mic is kept in line to a burst; the timestamps are a moment apart
    AMidiDevice keyboard;
    e.add_midi(1, &keyboard);
    const auto t = now_ns();
    keys.push_back({t - 10'000'000, {0x90, 60, 100, 0x90, 64, 90}});  // two messages in one block, 10 ms ago
    keys.push_back({t, {0x80, 60, 0}});
    e.poll_midi();
    MidiEvent a, b, c;
    assert(e.midi.pop(a) && e.midi.pop(b) && e.midi.pop(c) && a.d1 == 60 && b.d1 == 64 && (c.status & 0xF0) == 0x80);
    assert(a.sample == b.sample && c.sample - a.sample >= 479 && c.sample - a.sample <= 481);
    assert(std::abs(double(c.sample) - double(e.clock())) < 480);
    e.remove_midi(1);
    assert(e.reconnect() && !e.reconnect());  // told once that held keys will not be released

    // Headphones plugged in: new streams, and the clock goes on from where it was.
    const auto before = e.clock();
    speaker->b.error(speaker, speaker->b.self2, -1);
    e.reconnect();
    assert(speaker->written == 0);
    run(e, 250);
    assert(e.clock() == before + 250 * 192 && spread(run(e, 100)) == 0);

    // A phone that doesn't time its mic still says when things are heard.
    mic_timed = false;
    speaker->b.error(speaker, speaker->b.self2, -1);
    e.reconnect();
    run(e, 250);
    e.reconnect();
    assert(e.reported_capture_latency() == 0 && std::abs(double(e.reported_playback_latency()) - kTrip / 2) < 100);
    assert(e.heard_at_epoch_us(e.clock()) > e.sample_to_epoch_us(e.clock()) && e.sample_to_epoch_us(e.clock()) > 0);
    std::puts("ok");
}
