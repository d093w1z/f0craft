#include "session/session_take.hpp"

#include "midi/take_builder.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <vector>

namespace f0craft::session {

namespace {

double song_sec(std::uint64_t s, const Timeline& tl) {
    return tl.loop_start + (double(s) - double(tl.origin)) / tl.sample_rate;
}

void renumber(umds::Track& t) {
    for (std::size_t i = 0; i < t.notes.size(); ++i) {
        char id[24];
        std::snprintf(id, sizeof id, "n_%04zu", i + 1);
        t.notes[i].note_id = id;
    }
}

}  // namespace

umds::Track midi_take(std::span<const audio::MidiEvent> events, std::uint64_t end_sample, const Timeline& tl) {
    std::vector<midi::MidiEvent> ev;
    ev.reserve(events.size());
    for (const auto& e : events) {
        const auto type = e.status & 0xF0;
        const auto ch = std::uint8_t(e.status & 0x0F);
        if (type == 0x90 && e.d2 > 0) ev.push_back({e.sample, midi::EventType::NoteOn, ch, e.d1, e.d2, 0});
        else if (type == 0x80 || type == 0x90) ev.push_back({e.sample, midi::EventType::NoteOff, ch, e.d1, e.d2, 0});
        else if (type == 0xE0) ev.push_back({e.sample, midi::EventType::PitchWheel, ch, 0, 0,
                                             std::int16_t(((e.d2 << 7) | e.d1) - 8192)});
    }
    // build_take measures from origin_sample; shift onto the song timeline afterwards.
    const std::uint64_t origin = std::uint64_t(std::max<std::int64_t>(tl.origin, 0));
    auto track = midi::build_take(ev, {.sample_rate = tl.sample_rate, .origin_sample = origin, .end_sample = end_sample});
    const double shift = tl.loop_start + (double(origin) - double(tl.origin)) / tl.sample_rate;
    std::erase_if(track.notes, [&](const umds::Note& n) { return n.start_sec + shift < 0 || n.start_sec < 0; });
    for (auto& n : track.notes) n.start_sec += shift;
    track.role = "user_take";
    track.provenance = "live_capture";
    track.algorithm = "usb_midi";
    renumber(track);
    return track;
}

umds::Track harmonica_take(std::span<const HarpFrame> frames, const Timeline& tl, const std::string& key,
                           std::uint32_t hop, std::size_t min_frames) {
    umds::Track track{.track_id = "user_take", .role = "user_take", .instrument = "harmonica_diatonic_" + key,
                      .provenance = "live_capture", .algorithm = "aubio_yinfast"};
    std::vector<const HarpFrame*> run;

    auto flush = [&] {
        if (run.size() < min_frames) {
            run.clear();
            return;
        }
        std::map<int, int> votes;  // bend -> frames
        for (auto* f : run) ++votes[f->bend];
        const int bend = std::max_element(votes.begin(), votes.end(), [](auto& a, auto& b) { return a.second < b.second; })->first;
        std::vector<float> cents;
        int pitch = 0;
        double conf = 0;
        for (auto* f : run) {
            conf += f->confidence;
            if (f->bend != bend) continue;
            cents.push_back(f->cents);
            pitch = int(std::lround(f->midi_float - f->cents / 100.0));  // the resolved position's pitch
        }
        std::nth_element(cents.begin(), cents.begin() + cents.size() / 2, cents.end());
        const auto* first = run.front();
        const auto start = song_sec(first->sample, tl);
        if (start < 0) {
            run.clear();
            return;
        }
        umds::Note n{.pitch_midi = pitch,
                     .cents_offset = std::clamp(double(cents[cents.size() / 2]), -300.0, 50.0),
                     .start_sec = start,
                     .duration_sec = double(run.back()->sample - first->sample + hop) / tl.sample_rate,
                     .confidence = conf / double(run.size()),
                     .source = "f0craft_rt_aubio_yinfast",
                     .pitch_contour = std::vector<umds::ContourPoint>{},
                     .instrument_meta = umds::InstrumentMeta{.instrument = "harmonica_diatonic_" + key, .hole = first->hole,
                                                             .breath = dsp::to_string(first->breath),
                                                             .bend_semitones = double(bend)}};
        for (std::size_t i = 0; i < run.size(); i += 4)
            n.pitch_contour->push_back({double(run[i]->sample - first->sample) / tl.sample_rate, run[i]->freq_hz,
                                        (run[i]->midi_float - pitch) * 100.0});
        track.notes.push_back(std::move(n));
        run.clear();
    };

    for (const auto& f : frames) {
        const bool usable = f.pitched && f.resolved;
        if (!run.empty()) {
            const auto* last = run.back();
            const bool same = usable && f.hole == last->hole && f.breath == last->breath && f.sample - last->sample <= 3 * hop;
            if (!same) flush();
        }
        if (usable) run.push_back(&f);
    }
    flush();
    renumber(track);
    return track;
}

}  // namespace f0craft::session
