#include "session/session_take.hpp"

#include "midi/take_builder.hpp"

#include <algorithm>
#include <array>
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

// One note from its frames: the median semitone, and the median offset from it.
void add_note(umds::Track& track, std::span<const HarpFrame* const> run, const Timeline& tl, const std::string& instrument, std::uint32_t hop) {
    auto median = [](std::vector<float>& v) {
        std::nth_element(v.begin(), v.begin() + std::ptrdiff_t(v.size() / 2), v.end());
        return v[v.size() / 2];
    };
    std::vector<float> m;
    for (auto* f : run) m.push_back(f->midi_float);
    const int pitch = int(std::lround(median(m)));
    std::vector<float> cents;
    double conf = 0;
    for (auto* f : run) {
        cents.push_back((f->midi_float - float(pitch)) * 100.0f);
        conf += f->confidence;
    }
    const auto* first = run.front();
    const auto start = song_sec(first->sample, tl);
    if (start < 0) return;
    umds::Note n{.pitch_midi = pitch,
                 .cents_offset = std::clamp(double(median(cents)), -50.0, 50.0),
                 .start_sec = start,
                 .duration_sec = double(run.back()->sample - first->sample + hop) / tl.sample_rate,
                 .confidence = conf / double(run.size()),
                 .source = "f0craft_rt_aubio_yinfast",
                 .pitch_contour = std::vector<umds::ContourPoint>{},
                 .instrument_meta = umds::InstrumentMeta{.instrument = instrument}};
    for (std::size_t i = 0; i < run.size(); i += 4)
        n.pitch_contour->push_back({double(run[i]->sample - first->sample) / tl.sample_rate, run[i]->freq_hz,
                                    (run[i]->midi_float - float(pitch)) * 100.0});
    track.notes.push_back(std::move(n));
}

// How much each frame looks like the start of a syllable (log-odds): the bands get louder from
// before it to after it, and the pitch is unsure for a moment. Weights fitted on half of the sung
// recordings in experiments/11-instrument-validation/public_tunes.py and public_notes.py.
std::vector<float> syllable_starts(std::span<const HarpFrame> frames, double frames_per_sec) {
    constexpr float kUnsure = 2.84f, kRise = 0.237f, kRiseFromHere = 0.276f, kBase = -3.54f;
    const int n = int(frames.size()), side = int(std::lround(0.04 * frames_per_sec)), skip = side / 2;
    constexpr std::size_t kBands = std::tuple_size_v<dsp::BandLevels>;
    float loudest = -200;
    for (const auto& f : frames) loudest = std::max(loudest, *std::max_element(f.bands_db.begin(), f.bands_db.end()));
    std::vector<std::array<double, kBands>> sum(std::size_t(n) + 1);  // running, for means over any stretch
    sum[0].fill(0);
    for (int i = 0; i < n; ++i)
        for (std::size_t b = 0; b < kBands; ++b)
            sum[std::size_t(i) + 1][b] = sum[std::size_t(i)][b] + std::max(frames[std::size_t(i)].bands_db[b], loudest - 60);
    auto mean = [&](int from, int to, std::size_t b) {
        from = std::clamp(from, 0, n - 1), to = std::clamp(to, from + 1, n);
        return (sum[std::size_t(to)][b] - sum[std::size_t(from)][b]) / (to - from);
    };
    std::vector<float> out(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        double rise = 0, from_here = 0;
        for (std::size_t b = 0; b < kBands; ++b) {
            const double after = mean(i + skip + 1, i + skip + 1 + side, b);
            rise += std::max(0.0, after - mean(i - skip - side, i - skip, b)) / kBands;
            from_here += std::max(0.0, after - mean(i - 1, i + 2, b)) / kBands;
        }
        float sure = 1;
        for (int k = std::max(0, i - 6); k <= std::min(n - 1, i + 6); ++k) sure = std::min(sure, frames[std::size_t(k)].confidence);
        out[std::size_t(i)] = kBase + kUnsure * std::min(1 - sure, 0.5f) + kRise * float(std::min(rise, 15.0)) +
                              kRiseFromHere * float(std::min(from_here, 15.0));
    }
    return out;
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
        else if (type == 0xB0) ev.push_back({e.sample, midi::EventType::Control, ch, e.d1, e.d2, 0});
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
                           std::uint32_t hop, std::size_t min_frames, dsp::Layout layout) {
    const bool chromatic = layout == dsp::Layout::Chromatic;
    const std::string name = (chromatic ? "harmonica_chromatic_" : "harmonica_diatonic_") + key;
    umds::Track track{.track_id = "user_take", .role = "user_take", .instrument = name,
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
                     .instrument_meta = umds::InstrumentMeta{.instrument = name, .hole = first->hole,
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
            const bool same = usable && f.hole == last->hole && f.breath == last->breath && (!chromatic || f.bend == last->bend) && f.sample - last->sample <= 3 * hop;
            if (!same) flush();
        }
        if (usable) run.push_back(&f);
    }
    flush();
    renumber(track);
    return track;
}

umds::Track chord_take(std::span<const dsp::ChordFrame> frames, const Timeline& tl) {
    constexpr const char* kSource = "f0craft_rt_note_decomposition";
    umds::Track track{.track_id = "user_take", .role = "user_take", .instrument = "chords",
                      .provenance = "live_capture", .algorithm = kSource};
    auto sec = [&](std::uint64_t s) { return tl.loop_start + (double(s) - double(tl.origin)) / tl.sample_rate; };
    for (const auto& c : dsp::chord_spans(frames)) {
        if (sec(c.end) <= tl.loop_start) continue;  // during the count-in
        char id[24];
        std::snprintf(id, sizeof id, "ch_%03zu", track.chords.size() + 1);
        track.chords.push_back({.chord_id = id, .symbol = dsp::chord_symbol(c.chord), .root = dsp::chord_root(c.chord),
                                .quality = dsp::kChordQualities[std::size_t(c.chord / 12)].quality,
                                .start_sec = std::max(tl.loop_start, sec(c.start)), .end_sec = sec(c.end),
                                .confidence = std::clamp(double(c.confidence), 0.0, 1.0), .source = kSource,
                                .alternatives = {{dsp::chord_symbol(c.alternative),
                                                  std::clamp(double(c.alternative_confidence), 0.0, 1.0), kSource}}});
    }
    return track;
}

umds::Track pitched_take(std::span<const HarpFrame> frames, const Timeline& tl, const std::string& instrument,
                         std::uint32_t hop, std::size_t min_frames) {
    umds::Track track{.track_id = "user_take", .role = "user_take", .instrument = instrument,
                      .provenance = "live_capture", .algorithm = "aubio_yinfast"};
    std::vector<const HarpFrame*> run;

    auto flush = [&](std::size_t keep_tail) {  // keep_tail: frames already past the note, start the next run
        std::vector<const HarpFrame*> tail(run.end() - std::ptrdiff_t(keep_tail), run.end());
        run.resize(run.size() - keep_tail);
        if (run.size() >= min_frames) add_note(track, run, tl, instrument, hop);
        run = std::move(tail);
    };

    float anchor = 0;     // the run's note, from its first frames
    std::size_t away = 0;  // consecutive frames off the anchor
    for (const auto& f : frames) {
        if (!f.pitched) continue;
        if (!run.empty() && f.sample - run.back()->sample > 3 * hop) flush(0), away = 0;
        if (run.empty()) {
            run.push_back(&f);
            anchor = std::round(f.midi_float), away = 0;
            continue;
        }
        float floor_db = f.rms_db;
        for (std::size_t i = run.size() > 4 ? run.size() - 4 : 0; i < run.size(); ++i) floor_db = std::min(floor_db, run[i]->rms_db);
        if (run.size() >= min_frames && f.rms_db - floor_db >= 6.0f) {  // re-attack
            flush(0);
            run.push_back(&f);
            anchor = std::round(f.midi_float), away = 0;
            continue;
        }
        run.push_back(&f);
        away = std::abs(f.midi_float - anchor) > 0.7f ? away + 1 : 0;
        if (away == 3) {
            flush(3);
            anchor = std::round(run.front()->midi_float), away = 0;
        }
    }
    flush(0);
    renumber(track);
    return track;
}

umds::Track sung_take(std::span<const HarpFrame> frames, const Timeline& tl, const std::string& instrument, std::uint32_t hop) {
    constexpr float kChange = 14.0f;     // semitone-frames another pitch has to win back
    constexpr float kOffMost = 1.5f;     // semitones a frame can be off, at most: a glitch weighs little
    constexpr float kSyllable = -1.5f;   // log-odds above which a held pitch is cut
    constexpr float kGap = 0.05f, kShortest = 0.1f, kScoop = 0.25f, kNearby = 0.05f;  // s
    umds::Track track{.track_id = "user_take", .role = "user_take", .instrument = instrument,
                      .provenance = "live_capture", .algorithm = "aubio_yinfast"};
    const double fps = double(tl.sample_rate) / hop;
    auto count = [&](float sec) { return std::size_t(std::lround(sec * fps)); };
    const std::size_t shortest = count(kShortest), nearby = count(kNearby);

    std::vector<std::size_t> at;  // the pitched frames
    float lo = 200, hi = 0;
    for (std::size_t i = 0; i < frames.size(); ++i)
        if (frames[i].pitched) at.push_back(i), lo = std::min(lo, frames[i].midi_float), hi = std::max(hi, frames[i].midi_float);
    if (at.size() < shortest) return track;
    const auto starts = syllable_starts(frames, fps);

    // Viterbi over the semitones sung: each frame costs its distance, each change a fixed amount,
    // less where a syllable starts or after a silence.
    const int base = int(std::floor(lo)) - 1;
    const std::size_t states = std::size_t(int(std::ceil(hi)) + 2 - base);
    auto silence_before = [&](std::size_t k) { return k && double(frames[at[k]].sample - frames[at[k - 1]].sample) / tl.sample_rate > kGap; };
    std::vector<float> cost(states, 0.0f);
    std::vector<std::uint8_t> from(at.size() * states);  // at most 128 semitones
    for (std::size_t k = 0; k < at.size(); ++k) {
        std::array<float, 5> near;  // a median of 5 drops single-frame glitches
        for (std::size_t j = 0; j < 5; ++j)
            near[j] = frames[at[std::size_t(std::clamp(std::ptrdiff_t(k + j) - 2, std::ptrdiff_t(0), std::ptrdiff_t(at.size()) - 1))]].midi_float;
        std::nth_element(near.begin(), near.begin() + 2, near.end());
        const auto best = std::min_element(cost.begin(), cost.end());
        const auto best_state = std::uint8_t(best - cost.begin());
        const float lowest = *best, change = kChange * (silence_before(k) ? 0.3f : 1.0f) -
                                             3 * std::clamp(starts[at[k]] - kSyllable + 2, 0.0f, 4.0f);
        for (std::size_t s = 0; s < states; ++s) {
            const bool stay = cost[s] <= lowest + change;
            from[k * states + s] = stay ? std::uint8_t(s) : best_state;
            cost[s] = (stay ? cost[s] - lowest : change) + std::min(std::abs(near[2] - float(base + int(s))), kOffMost);
        }
    }
    struct Piece { int pitch; std::size_t from, to; };  // frames from..to
    std::vector<Piece> held, pieces;
    auto s = std::size_t(std::min_element(cost.begin(), cost.end()) - cost.begin());
    for (std::size_t k = at.size(); k-- > 0;) {  // backwards: each piece grows at its start
        const int pitch = base + int(s);
        if (held.empty() || held.back().pitch != pitch || silence_before(k + 1 < at.size() ? k + 1 : 0)) held.push_back({pitch, at[k], at[k] + 1});
        held.back().from = at[k];
        s = from[k * states + s];
    }
    std::reverse(held.begin(), held.end());

    // Cut held pitches at syllables, the clearest first.
    for (const auto& h : held) {
        std::vector<std::size_t> order, cuts{h.from, h.to};
        for (std::size_t i = h.from + shortest; i + shortest <= h.to; ++i)
            if (starts[i] >= kSyllable) order.push_back(i);
        std::stable_sort(order.begin(), order.end(), [&](auto a, auto b) { return starts[a] > starts[b]; });
        for (auto i : order)
            if (std::all_of(cuts.begin(), cuts.end(), [&](auto c) { return (i > c ? i - c : c - i) >= shortest; })) cuts.push_back(i);
        std::sort(cuts.begin(), cuts.end());
        for (std::size_t i = 0; i + 1 < cuts.size(); ++i) pieces.push_back({h.pitch, cuts[i], cuts[i + 1]});
    }
    // A short piece leading up into a longer one is its scoop, unless a syllable starts between.
    for (std::size_t i = 0; i + 1 < pieces.size();) {
        const auto &a = pieces[i], &b = pieces[i + 1];
        const std::size_t la = b.from - a.from, side = count(0.04f), upto = std::min(frames.size(), b.from + side);
        const int up = b.pitch - a.pitch;
        const bool syllable = *std::max_element(starts.begin() + std::ptrdiff_t(b.from - std::min(side, b.from)), starts.begin() + std::ptrdiff_t(upto)) > 0;
        if (b.from <= a.to + 2 && up >= 1 && up <= 2 && !syllable && la < count(kScoop) && b.to - b.from > la) {
            pieces[i + 1].from = a.from;
            pieces.erase(pieces.begin() + std::ptrdiff_t(i));
            if (i) --i;
        } else {
            ++i;
        }
    }
    for (const auto& p : pieces) {
        if (p.to - p.from < shortest) continue;
        std::size_t start = p.from - std::min(nearby, p.from);  // the syllable's own start, if there is one nearby
        for (std::size_t i = start; i < std::min(p.from + nearby + 1, p.to - 3); ++i)
            if (starts[i] > starts[start]) start = i;
        if (starts[start] <= kSyllable) start = p.from;
        std::vector<const HarpFrame*> run;
        for (std::size_t i = start; i < p.to; ++i)
            if (frames[i].pitched && std::abs(frames[i].midi_float - float(p.pitch)) < 0.7f) run.push_back(&frames[i]);
        if (run.size() < 5) continue;
        const auto before = track.notes.size();
        add_note(track, run, tl, instrument, hop);
        if (track.notes.size() == before) continue;  // began before the song
        auto& n = track.notes.back();  // the note's time is the syllable's, not its first frame on pitch
        const double was = n.start_sec;
        n.start_sec = std::max(0.0, song_sec(frames[start].sample, tl));
        n.duration_sec = double(frames[p.to - 1].sample - frames[start].sample + hop) / tl.sample_rate;
        for (auto& c : *n.pitch_contour) c.t_offset_sec += was - n.start_sec;
    }
    renumber(track);
    return track;
}

void to_song_time(umds::Track& take, double rate) {
    for (auto& n : take.notes) {
        n.start_sec *= rate;
        n.duration_sec *= rate;
        if (n.pitch_contour)
            for (auto& c : *n.pitch_contour) c.t_offset_sec *= rate;
    }
    for (auto& c : take.chords) c.start_sec *= rate, c.end_sec *= rate;
}

}  // namespace f0craft::session
