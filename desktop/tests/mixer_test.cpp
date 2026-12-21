// The mixer: every pair of mute and solo on two tracks gives the sound of those that should be heard, and a
// track's level set to -6 dB halves its sound.
#include "export.hpp"

#include <cassert>
#include <cmath>

using namespace f0craft::desk;

namespace {
// Rendered: the loudness of the first track's note and of the second's.
std::pair<double, double> render(Project& p, const std::vector<te::AudioTrack*>& tracks, const juce::File& dir) {
    static int n = 0;
    juce::String error;
    juce::Array<juce::File> out;
    Exporting x(p, {.tracks = tracks, .from = 0, .to = 2, .format = ExportJob::wav, .dest = dir.getChildFile("mix" + juce::String(++n) + ".wav")},
                [&](juce::String e, juce::Array<juce::File> f) { error = e, out = f; });
    for (int i = 0; i < 600 && !x.finished(); ++i) juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    assert(x.finished() && error.isEmpty() && out.size() == 1);
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r(formats.createReaderFor(out[0]));
    assert(r);
    juce::AudioBuffer<float> b(int(r->numChannels), int(r->lengthInSamples));
    r->read(&b, 0, b.getNumSamples(), 0, true, true);
    const auto rms = [&](double from, double to) {
        const int a = int(from * r->sampleRate), len = int((to - from) * r->sampleRate);
        double s = 0;
        for (int c = 0; c < b.getNumChannels(); ++c) s += double(b.getRMSLevel(c, a, len)) * b.getRMSLevel(c, a, len);
        return std::sqrt(s / b.getNumChannels());
    };
    return {rms(0.1, 0.45), rms(1.1, 1.45)};
}
}  // namespace

int main() {
    const juce::ScopedJuceInitialiser_GUI juce_;
    te::Engine engine(std::make_unique<te::PropertyStorage>("f0craft-mixer-test"), nullptr, std::make_unique<Behaviour>());
    auto pr = Project::empty(engine, 120);
    pr->set_bpm(120);
    pr->add_midi_track("One");
    pr->add_midi_track("Two");
    for (auto& part : pr->parts) part.clip->setEnd(te::TimePosition::fromSeconds(4), false);
    pr->parts[0].clip->getSequence().addNote(69, te::BeatPosition(), te::BeatDuration::fromBeats(1), 100, 0, nullptr);         // 0 to 0.5 s
    pr->parts[1].clip->getSequence().addNote(64, te::BeatPosition::fromBeats(2), te::BeatDuration::fromBeats(1), 100, 0, nullptr);  // 1 to 1.5 s
    auto& a = *pr->parts[0].track;
    auto& b = *pr->parts[1].track;
    std::vector<te::AudioTrack*> both{&a, &b};
    assert(pr->edit->getMasterPluginList().findFirstPluginOfType<te::LevelMeterPlugin>());  // the master's meter
    assert(a.getLevelMeterPlugin() && b.getLevelMeterPlugin());

    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("f0craft-mixer-test-" + juce::String::toHexString(juce::Random().nextInt64()));
    assert(dir.createDirectory());

    const auto [one, two] = render(*pr, both, dir);
    assert(one > 1e-3 && two > 1e-3);

    // Mute and solo, each of the 16 ways on the two tracks.
    for (int k = 0; k < 16; ++k) {
        const bool mute_a = k & 1, mute_b = k & 2, solo_a = k & 4, solo_b = k & 8;
        pr->set_mute(a, mute_a), pr->set_mute(b, mute_b), pr->set_solo(a, solo_a), pr->set_solo(b, solo_b);
        const bool any = solo_a || solo_b;
        const bool hear_a = !mute_a && (!any || solo_a), hear_b = !mute_b && (!any || solo_b);
        const auto [x, y] = render(*pr, both, dir);
        assert(hear_a ? std::abs(x / one - 1) < 0.02 : x < one * 1e-3);
        assert(hear_b ? std::abs(y / two - 1) < 0.02 : y < two * 1e-3);
    }
    pr->set_mute(a, false), pr->set_mute(b, false), pr->set_solo(a, false), pr->set_solo(b, false);

    // -6 dB: half as loud as at 0 dB, and the other track as it was.
    pr->set_volume(a, 0), pr->set_volume(b, 0), pr->set_master_volume(0);
    const auto [full, full_b] = render(*pr, both, dir);
    pr->set_volume(a, -6);
    assert(std::abs(a.getVolumePlugin()->getVolumeDb() + 6) < 1e-3);
    const auto [half, still] = render(*pr, both, dir);
    assert(std::abs(half / full - 0.5) < 0.01);
    assert(std::abs(still / full_b - 1) < 0.02);
    pr->set_volume(a, 0);

    // The master too.
    pr->set_master_volume(-6);
    const auto [m1, m2] = render(*pr, both, dir);
    assert(std::abs(m1 / full - 0.5) < 0.01 && std::abs(m2 / full_b - 0.5) < 0.01);

    dir.deleteRecursively();
    return 0;
}
