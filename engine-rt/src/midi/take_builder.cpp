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

    constexpr std::size_t kNone = SIZE_MAX;
    std::array<std::array<std::size_t, 128>, 16> held;  // index of the sounding note per key
    for (auto& ch : held) ch.fill(kNone);
    std::array<std::int16_t, 16> wheel{};
    std::array<double, 16> range;  // bend range, semitones
    range.fill(opt.bend_range_semitones);
    std::array<bool, 16> pedal{};
    std::array<std::array<bool, 128>, 16> released{};  // key let go while the pedal held it
    std::array<std::uint8_t, 16> rpn_msb, rpn_lsb;
    rpn_msb.fill(127), rpn_lsb.fill(127);  // 127/127 = RPN null
    auto cents_of = [&](int ch, std::int16_t bend) { return bend * range[ch] * 100.0 / 8192.0; };

    auto add_point = [&](umds::Note& n, int ch, std::uint64_t at, std::int16_t bend) {
        if (!n.pitch_contour) n.pitch_contour.emplace();
        const double cents = cents_of(ch, bend);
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
                // A held key can't be struck again: its NoteOff was lost, unless the pedal held it.
                close(slot, e.sample_index, !released[ch][e.note & 0x7F]);
                released[ch][e.note & 0x7F] = false;
                char id[24];
                std::snprintf(id, sizeof id, "n_%04zu", track.notes.size() + 1);
                umds::Note n{.note_id = id, .pitch_midi = e.note & 0x7F, .cents_offset = 0.0,
                             .start_sec = sec(e.sample_index), .velocity = e.velocity & 0x7F,
                             .confidence = 1.0, .source = "usb_midi"};
                if (wheel[ch] != 0) add_point(n, ch, e.sample_index, wheel[ch]);
                slot = track.notes.size();
                track.notes.push_back(std::move(n));
                break;
            }
            case EventType::NoteOff:  // without a NoteOn (key pressed before capture): ignored
                if (pedal[ch] && held[ch][e.note & 0x7F] != kNone) released[ch][e.note & 0x7F] = true;
                else close(held[ch][e.note & 0x7F], e.sample_index, false);
                break;
            case EventType::PitchWheel:
                wheel[ch] = e.bend;
                for (auto i : held[ch])
                    if (i != kNone) add_point(track.notes[i], ch, e.sample_index, e.bend);
                break;
            case EventType::Control:
                switch (e.note & 0x7F) {
                    case 64:  // sustain pedal
                        pedal[ch] = e.velocity >= 64;
                        if (!pedal[ch])
                            for (int k = 0; k < 128; ++k)
                                if (released[ch][k]) close(held[ch][k], e.sample_index, false), released[ch][k] = false;
                        break;
                    case 101: rpn_msb[ch] = e.velocity; break;
                    case 100: rpn_lsb[ch] = e.velocity; break;
                    case 6:  // data entry MSB: semitones
                        if (rpn_msb[ch] == 0 && rpn_lsb[ch] == 0) range[ch] = e.velocity & 0x7F;
                        break;
                    case 38:  // data entry LSB: cents
                        if (rpn_msb[ch] == 0 && rpn_lsb[ch] == 0) range[ch] = std::floor(range[ch]) + (e.velocity & 0x7F) / 100.0;
                        break;
                    case 98: case 99: rpn_msb[ch] = rpn_lsb[ch] = 127; break;  // NRPN: not ours
                }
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
