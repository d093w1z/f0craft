// Automation and tempo: a volume ramp is in the rendered sound; a change from 4/4 at 120 to 3/4 at 90 moves the
// bars after it, and the clips that follow the beats; the practice speed is a factor over all of it.
#include "export.hpp"

#include <cassert>
#include <cmath>

using namespace f0craft::desk;

namespace {
// The loudness of [0, 1) and [3, 4) seconds of the track.
std::pair<double, double> ends(Project& p, te::AudioTrack& t, const juce::File& dir) {
    static int n = 0;
    juce::String error;
    juce::Array<juce::File> out;
    Exporting x(p, {.tracks = {&t}, .from = 0, .to = 4, .format = ExportJob::wav, .dest = dir.getChildFile("a" + juce::String(++n) + ".wav")},
                [&](juce::String e, juce::Array<juce::File> f) { error = e, out = f; });
    for (int i = 0; i < 600 && !x.finished(); ++i) juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    assert(x.finished() && error.isEmpty() && out.size() == 1);
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r(formats.createReaderFor(out[0]));
    assert(r);
    juce::AudioBuffer<float> b(int(r->numChannels), int(r->lengthInSamples));
    r->read(&b, 0, b.getNumSamples(), 0, true, true);
    const int sec = int(r->sampleRate);
    assert(b.getNumSamples() >= 4 * sec - 64);
    const auto rms = [&](int from) { return double(b.getRMSLevel(0, from, sec - 64)); };
    return {rms(0), rms(3 * sec)};
}
bool near(double a, double b) { return std::abs(a - b) < 0.002; }
}  // namespace

int main() {
    const juce::ScopedJuceInitialiser_GUI juce_;
    te::Engine engine(std::make_unique<te::PropertyStorage>("f0craft-automation-test"), nullptr, std::make_unique<Behaviour>());
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("f0craft-automation-test-" + juce::String::toHexString(juce::Random().nextInt64()));
    assert(dir.createDirectory());

    // A volume ramp, from quiet to full, over a held note.
    {
        auto pr = Project::empty(engine, 120);
        pr->add_midi_track("Organ");
        auto& t = *pr->parts[0].track;
        pr->set_sound(t, Project::Sound::organ);
        pr->parts[0].clip->setEnd(te::TimePosition::fromSeconds(5), false);
        pr->parts[0].clip->getSequence().addNote(60, te::BeatPosition(), te::BeatDuration::fromBeats(10), 100, 0, nullptr);
        const auto [p0, p3] = ends(*pr, t, dir);
        assert(p0 > 1e-3 && p3 > 1e-3);

        const auto params = Project::automatable(t);
        assert(params.size() >= 2);
        auto& vol = *params[0];
        assert(pr->add_point(vol, 0, te::decibelsToVolumeFaderPosition(-40)) == 0);
        assert(pr->add_point(vol, 4, te::decibelsToVolumeFaderPosition(0)) == 1);
        const int moved = pr->add_point(vol, 2, 0.5f);
        pr->remove_point(vol, moved);
        assert(vol.getCurve().getNumPoints() == 2);
        assert(pr->move_point(vol, 1, 3.5, te::decibelsToVolumeFaderPosition(0)) == 1);
        const auto [a0, a3] = ends(*pr, t, dir);
        assert(a3 / a0 > 5 * (p3 / p0));
        assert(a0 < p0 * 0.3);
        pr->undo(), pr->undo();
        assert(vol.getCurve().getNumPoints() == 3);

        // Effects' parameters are there to automate too.
        pr->add_effect(&t, Project::Effect::delay);
        assert(Project::automatable(t).size() > params.size());
    }

    // 4/4 at 120, then 3/4 at 90 from bar 2 (from 0).
    {
        auto pr = Project::empty(engine, 120);
        pr->add_midi_track("Follows");
        pr->add_midi_track("Stays");
        auto& follows = *pr->parts[0].clip;
        auto& stays = *pr->parts[1].clip;
        pr->move_clip(follows, 8), pr->move_clip(stays, 8);
        pr->set_follows_tempo(stays, false);
        assert(Project::follows_tempo(follows) && !Project::follows_tempo(stays));
        assert(near(pr->bar_time(3), 6) && near(pr->bar_time(4), 8));

        pr->set_tempo_change(2, 90, 3, 4);
        const auto ch = pr->tempo_changes();
        assert(ch.size() == 2);
        assert(ch[0].bar == 0 && near(ch[0].bpm, 120) && ch[0].num == 4);
        assert(ch[1].bar == 2 && near(ch[1].bpm, 90) && ch[1].num == 3 && ch[1].den == 4);
        assert(near(pr->bar_time(1), 2) && near(pr->bar_time(2), 4));
        assert(near(pr->bar_time(3), 6) && near(pr->bar_time(4), 8) && near(pr->bar_time(5), 10));
        // Beat 16 was at 8 s; now 8 beats of 120 and 8 of 90.
        assert(near(follows.getPosition().getStart().inSeconds(), 4 + 8 * 60.0 / 90));
        assert(near(stays.getPosition().getStart().inSeconds(), 8));

        // Half speed: twice the played seconds everywhere, the same song seconds and tempi.
        pr->set_speed(0.5);
        assert(near(pr->bar_time(3), 6));
        assert(near(pr->edit->tempoSequence.toTime(te::tempo::BarsAndBeats{.bars = 3}).inSeconds(), 12));
        assert(near(pr->tempo_changes()[1].bpm, 90) && near(pr->edit->tempoSequence.getTempo(1)->getBpm(), 45));
        assert(near(follows.getPosition().getStart().inSeconds(), 2 * (4 + 8 * 60.0 / 90)));
        assert(near(stays.getPosition().getStart().inSeconds(), 16));
        pr->set_speed(1);

        pr->remove_tempo_change(2);
        assert(pr->tempo_changes().size() == 1 && near(pr->bar_time(3), 6));
        assert(near(follows.getPosition().getStart().inSeconds(), 8));
        pr->undo();
        assert(pr->tempo_changes().size() == 2);
    }
    dir.deleteRecursively();
    return 0;
}
