#include "midi/take_builder.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <random>

namespace f0craft::midi {

umds::Track build_take(std::span<const MidiEvent> events, const TakeOptions& opt) {
    umds::Track track{.track_id = opt.track_id, .role = "user_take", .instrument = opt.instrument,
                      .provenance = "live_capture", .algorithm = "usb_midi"};
    const double sr = opt.sample_rate;
    auto sec = [&](std::uint64_t s) { return (double(s) - double(opt.origin_sample)) / sr; };
    auto cents_of = [&](std::int16_t bend) { return bend * opt.bend_range_semitones * 100.0 / 8192.0; };

    constexpr std::size_t kNone = SIZE_MAX;
    std::array<std::array<std::size_t, 128>, 16> held;  // index of the sounding note per key
    for (auto& ch : held) ch.fill(kNone);
    std::array<std::int16_t, 16> wheel{};

    auto add_point = [&](umds::Note& n, std::uint64_t at, std::int16_t bend) {
        if (!n.pitch_contour) n.pitch_contour.emplace();
        const double cents = cents_of(bend);
        const double hz = opt.tuning_a4_hz * std::exp2((n.pitch_midi + cents / 100.0 - 69.0) / 12.0);
        n.pitch_contour->push_back({std::max(0.0, sec(at) - n.start_sec), hz, cents});
    };
    // Ends the note sounding on a key. `lost_off`: no NoteOff was seen for it.
    auto close = [&](std::size_t& slot, std::uint64_t at, bool lost_off) {
        if (slot == kNone) return;
        auto& n = track.notes[slot];
        n.duration_sec = std::max(0.0, sec(at) - n.start_sec);
        if (lost_off) n.confidence = 0.5;
        slot = kNone;
    };

    for (const auto& e : events) {
        const auto ch = e.channel & 0x0F;
        switch (e.type) {
            case EventType::NoteOn: {
                auto& slot = held[ch][e.note & 0x7F];
                close(slot, e.sample_index, true);  // a held key can't be struck again: its NoteOff was lost
                char id[24];
                std::snprintf(id, sizeof id, "n_%04zu", track.notes.size() + 1);
                umds::Note n{.note_id = id, .pitch_midi = e.note & 0x7F, .cents_offset = 0.0,
                             .start_sec = sec(e.sample_index), .velocity = e.velocity & 0x7F,
                             .confidence = 1.0, .source = "usb_midi"};
                if (wheel[ch] != 0) add_point(n, e.sample_index, wheel[ch]);
                slot = track.notes.size();
                track.notes.push_back(std::move(n));
                break;
            }
            case EventType::NoteOff:  // without a NoteOn (key pressed before capture): ignored
                close(held[ch][e.note & 0x7F], e.sample_index, false);
                break;
            case EventType::PitchWheel:
                wheel[ch] = e.bend;
                for (auto i : held[ch])
                    if (i != kNone) add_point(track.notes[i], e.sample_index, e.bend);
                break;
        }
    }
    for (auto& chan : held)
        for (auto& slot : chan) close(slot, opt.end_sample, true);
    return track;
}

umds::Document make_take_document(umds::Track track, const TakeOptions& opt, std::string title) {
    umds::Document doc;
    doc.song_id = uuid4();
    doc.metadata = {.title = std::move(title), .duration_sec = std::max(0.0, (double(opt.end_sample) - double(opt.origin_sample)) / opt.sample_rate),
                    .source_type = "live_capture", .sample_rate = int(opt.sample_rate),
                    .tuning_a4_hz = opt.tuning_a4_hz};
    doc.tracks.push_back(std::move(track));
    return doc;
}

std::string uuid4() {
    std::random_device rd;
    std::array<unsigned char, 16> b;
    for (auto& x : b) x = static_cast<unsigned char>(rd());
    b[6] = (b[6] & 0x0F) | 0x40;
    b[8] = (b[8] & 0x3F) | 0x80;
    char s[37];
    std::snprintf(s, sizeof s, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", b[0], b[1],
                  b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
    return s;
}

}  // namespace f0craft::midi
