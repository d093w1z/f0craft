// Clips: select, move, trim, split, duplicate, loop, fade and remove, each by its function, times to 1 ms;
// a drag is one undo step, and notes keep what they say through split and duplicate.
#include "tracks_view.hpp"

#include <nlohmann/json.hpp>

#include <cassert>
#include <cmath>

using namespace f0craft;
using namespace f0craft::desk;

static bool ms(double a, double b) { return std::abs(a - b) < 5e-4; }
static double start(const te::Clip& c) { return c.getPosition().getStart().inSeconds(); }
static double end(const te::Clip& c) { return c.getPosition().getEnd().inSeconds(); }

// All a note says but where it is.
static std::string details(const te::MidiNote& n) {
    const auto x = note_of(n, 0, 120);
    nlohmann::json j{x.note_id, x.pitch_midi, x.cents_offset, x.duration_sec, x.confidence, x.source};
    if (x.pitch_contour) j.push_back(*x.pitch_contour);
    if (x.instrument_meta) j.push_back(*x.instrument_meta);
    return j.dump();
}
static std::vector<std::string> notes(te::Clip* c) {
    std::vector<std::string> v;
    for (auto* n : dynamic_cast<te::MidiClip*>(c)->getSequence().getNotes()) v.push_back(details(*n));
    return v;
}

int main() {
    const juce::ScopedJuceInitialiser_GUI juce_;
    te::Engine engine(std::make_unique<te::PropertyStorage>("f0craft-clips-test"), nullptr, std::make_unique<Behaviour>());
    auto pr = Project::empty(engine, 120);
    auto& p = *pr;
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("f0craft-clips-test");
    dir.createDirectory();
    const auto wav = dir.getChildFile("tone.wav");
    wav.deleteFile();
    {
        juce::WavAudioFormat fmt;
        std::unique_ptr<juce::FileOutputStream> out(wav.createOutputStream());
        std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(out.get(), 44100, 1, 16, {}, 0));
        out.release();
        juce::AudioBuffer<float> b(1, 44100);
        b.clear();
        assert(w->writeFromAudioSampleBuffer(b, 0, b.getNumSamples()));
    }

    // A part from 0 to 1 s with two notes that say much, and a second of sound at 2 s on an audio track.
    auto bass = p.add_midi_track("Bass");
    te::Clip* part = p.parts[0].clip.get();
    auto& seq = p.parts[0].clip->getSequence();
    umds::InstrumentMeta meta;
    meta.instrument = "voice";
    for (int i = 0; i < 2; ++i) {
        auto* n = seq.addNote(60 + i, te::BeatPosition::fromBeats(i * .5), te::BeatDuration::fromBeats(.4), 90, 0, nullptr);
        put_details(*n, {.note_id = "n" + std::to_string(i), .pitch_midi = 60 + i, .cents_offset = -12.5, .confidence = .7, .source = "pyin",
                         .pitch_contour = std::vector<umds::ContourPoint>{{0, 261.6, 0}, {.1, 262.4, 5.5}}, .instrument_meta = meta});
    }
    const auto said = notes(part);
    auto voice = p.add_audio_track("Voice");
    assert(p.add_files({wav}, 2, voice.get()).tracks.size() == 1);
    te::Clip* sound = voice->getClips()[0];
    assert(ms(start(*sound), 2) && ms(end(*sound), 3));

    Lanes l;
    l.tracks = Lanes::of(p), l.tempo_of(*p.edit);
    l.line = Timeline{100, 0, Lanes::kHead}, l.line.beat_len = .5;

    // Select: a click, Shift adds and takes out, a click on one selected keeps the rest, a box, all.
    l.click(part, false);
    assert(l.selected() == std::vector<te::Clip*>{part});
    l.click(sound, true);
    assert(l.selected().size() == 2 && l.has(sound));
    l.click(part, false);
    assert(l.selected().size() == 2);
    l.click(sound, true);
    assert(l.selected() == std::vector<te::Clip*>{part});
    l.click(nullptr, false);
    assert(l.selected().empty());
    const float mid1 = float(l.top(1) + Lanes::kLane / 2);
    l.box({l.line.X(2.5), mid1 - 5, 20, 10}, {});
    assert(l.selected() == std::vector<te::Clip*>{sound});
    l.box({l.line.X(.5), float(l.top(0)), l.line.X(2.5) - l.line.X(.5), float(Lanes::kLane * 2)}, {});
    assert(l.selected().size() == 2);
    l.box({l.line.X(5), float(l.top(0)), 10, 10}, {part});
    assert(l.selected() == std::vector<te::Clip*>{part});
    l.all();
    assert(l.selected().size() == 2);

    // Snap as the roll: 50 pixels a beat, eighths; Alt to the millisecond.
    assert(ms(l.snap(1.13, false), 1.25) && ms(l.snap(1.1304, true), 1.13));

    // Move over time, to the millisecond.
    assert(p.move_clip(*sound, 3.0004).isEmpty());
    assert(ms(start(*sound), 3) && ms(end(*sound), 4) && p.undo_steps()[0] == "Move clip");
    p.undo();
    assert(ms(start(*sound), 2));
    // Over tracks: sound onto the part's track, a part not onto a track of sound.
    assert(p.move_clip(*sound, 2, bass.get()).isEmpty() && sound->getTrack() == bass.get());
    p.undo();
    assert(sound->getTrack() == voice.get());
    assert(Project::refusal(*part, *voice).isNotEmpty() && Project::refusal(*sound, *bass).isEmpty());
    assert(p.move_clip(*part, 0, voice.get()).isNotEmpty() && part->getTrack() == bass.get());

    // A drag is one undo step.
    const int steps = p.undo_steps().size();
    p.drag_begin("Move clip");
    for (const double t : {2.1, 2.5, 3.25}) p.move_clip(*sound, t);
    p.drag_end();
    assert(ms(start(*sound), 3.25) && p.undo_steps().size() == steps + 1);
    p.undo();
    assert(ms(start(*sound), 2));

    // Trim both ends; what plays stays where it was, and no more than the sound.
    p.trim_start(*sound, 2.2504);
    assert(ms(start(*sound), 2.25) && ms(end(*sound), 3) && ms(sound->getPosition().getOffset().inSeconds(), .25));
    p.trim_start(*sound, 1);
    assert(ms(start(*sound), 2) && ms(sound->getPosition().getOffset().inSeconds(), 0));
    p.trim_end(*sound, 2.75);
    assert(ms(end(*sound), 2.75));
    p.trim_end(*sound, 9);
    assert(ms(end(*sound), 3));
    p.undo(), p.undo(), p.undo(), p.undo();
    assert(ms(start(*sound), 2) && ms(end(*sound), 3));

    // Fades on sound.
    auto* a = dynamic_cast<te::AudioClipBase*>(sound);
    p.set_fades(*a, .1, .2);
    assert(ms(a->getFadeIn().inSeconds(), .1) && ms(a->getFadeOut().inSeconds(), .2) && p.undo_steps()[0] == "Fade");
    p.undo();
    assert(a->getFadeIn().inSeconds() == 0);

    // Split at a time: two halves, the notes as they were in both.
    auto halves = p.split({part, sound}, .5);
    assert(halves.size() == 1 && ms(end(*part), .5) && ms(start(*halves[0]), .5) && ms(end(*halves[0]), 1));
    assert(notes(halves[0]) == said && notes(part) == said);
    p.undo();
    assert(ms(end(*part), 1) && bass->getClips().size() == 1);
    halves = p.split({sound}, 2.4);
    assert(halves.size() == 1 && ms(end(*sound), 2.4) && ms(start(*halves[0]), 2.4) && ms(halves[0]->getPosition().getOffset().inSeconds(), .4));
    p.undo();

    // Duplicate: right after them, or by as much as asked; notes as they were.
    auto copies = p.duplicate({part});
    assert(copies.size() == 1 && ms(start(*copies[0]), 1) && ms(end(*copies[0]), 2) && notes(copies[0]) == said);
    p.undo();
    copies = p.duplicate({part, sound}, 4.0);
    assert(copies.size() == 2 && ms(start(*copies[0]), 4) && ms(start(*copies[1]), 6) && copies[1]->getTrack() == voice.get());
    p.undo();
    assert(bass->getClips().size() == 1 && voice->getClips().size() == 1);

    // Loop by its end: what it holds, again and again.
    p.loop_to(*part, 3.0004);
    assert(part->isLooping() && ms(end(*part), 3) && ms(part->getLoopLength().inSeconds(), 1) && notes(part) == said);
    p.undo();
    assert(!part->isLooping() && ms(end(*part), 1));

    // Remove.
    p.remove_clips({part, sound});
    assert(bass->getClips().isEmpty() && voice->getClips().isEmpty() && p.parts.empty());
    p.undo();
    assert(bass->getClips().size() == 1 && voice->getClips().size() == 1);
    return 0;
}
