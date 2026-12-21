// Instruments: each of the eight presets sounds, without clipping, for chords from C2 to C6; a folder of samples
// named by note is mapped to the right notes; a part's name picks a fitting preset.
#include "export.hpp"

#include <cassert>
#include <cmath>

using namespace f0craft::desk;

int main() {
    const juce::ScopedJuceInitialiser_GUI juce_;
    te::Engine engine(std::make_unique<te::PropertyStorage>("f0craft-instruments-test"), nullptr, std::make_unique<Behaviour>());
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("f0craft-instruments-test-" + juce::String::toHexString(juce::Random().nextInt64()));
    assert(dir.createDirectory());

    assert(Project::sound_for("Bass guitar") == Project::Sound::bass);
    assert(Project::sound_for("Harmonica") == Project::Sound::reed);
    assert(Project::sound_for("Strings") == Project::Sound::strings);
    assert(Project::sound_for("Vocals") == Project::Sound::lead);
    assert(Project::sound_for("Piano") == Project::Sound::piano);
    assert(Project::sound_for("Other") == Project::Sound::plain);

    auto pr = Project::empty(engine, 120);
    pr->add_midi_track("Part");
    auto& track = *pr->parts[0].track;
    pr->parts[0].clip->setEnd(te::TimePosition::fromSeconds(6), false);

    const int roots[] = {36, 48, 60, 72, 84};  // C2 to C6, a chord on each
    for (int i = 0; i < 5; ++i)
        for (int third : {0, 4, 7})
            pr->parts[0].clip->getSequence().addNote(roots[i] + third, te::BeatPosition::fromBeats(i * 2), te::BeatDuration::fromBeats(1), 100, 0, nullptr);

    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    int n = 0;
    for (int s = 0; s < Project::kSounds; ++s) {
        pr->set_sound(track, Project::Sound(s));
        assert(pr->sound_of(track) == Project::sound_name(Project::Sound(s)));
        juce::String error;
        juce::Array<juce::File> out;
        Exporting x(*pr, {.tracks = {&track}, .from = 0, .to = 6, .format = ExportJob::wav, .dest = dir.getChildFile("s" + juce::String(++n) + ".wav")},
                    [&](juce::String e, juce::Array<juce::File> f) { error = e, out = f; });
        for (int i = 0; i < 1000 && !x.finished(); ++i) juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
        assert(x.finished() && error.isEmpty() && out.size() == 1);
        std::unique_ptr<juce::AudioFormatReader> r(formats.createReaderFor(out[0]));
        assert(r);
        juce::AudioBuffer<float> b(int(r->numChannels), int(r->lengthInSamples));
        r->read(&b, 0, b.getNumSamples(), 0, true, true);
        for (int i = 0; i < 5; ++i) {
            const int a = int((i + 0.05) * r->sampleRate), len = int(0.4 * r->sampleRate);
            float peak = 0, rms = 0;
            for (int c = 0; c < b.getNumChannels(); ++c) peak = std::max(peak, b.getMagnitude(c, a, len)), rms = std::max(rms, b.getRMSLevel(c, a, len));
            assert(rms > 2e-3f);   // sounds
            assert(peak < 0.99f);  // does not clip
        }
    }

    // Samples named by note.
    const auto samples = dir.getChildFile("samples");
    assert(samples.createDirectory());
    for (auto name : {"C3.wav", "60.wav", "F#4.wav", "notanote.wav"}) {
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::FileOutputStream> os(samples.getChildFile(name).createOutputStream());
        std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(os.get(), 44100, 1, 16, {}, 0));
        assert(w);
        os.release();
        juce::AudioBuffer<float> b(1, 4410);
        for (int i = 0; i < b.getNumSamples(); ++i) b.setSample(0, i, 0.3f * std::sin(i * 0.1f));
        w->writeFromAudioSampleBuffer(b, 0, b.getNumSamples());
    }
    const auto map = Project::sample_map(samples);
    assert(map.size() == 3);
    assert(map[0].key == 48 && map[0].low == 0 && map[0].high == 54);
    assert(map[1].key == 60 && map[1].low == 55 && map[1].high == 63);
    assert(map[2].key == 66 && map[2].low == 64 && map[2].high == 127);

    assert(pr->set_samples(track, samples).isEmpty());
    auto* sampler = track.pluginList.findFirstPluginOfType<te::SamplerPlugin>();
    assert(sampler && !track.pluginList.findFirstPluginOfType<te::FourOscPlugin>() && sampler->getNumSounds() == 3);
    for (int i = 0; i < 3; ++i)
        assert(sampler->getKeyNote(i) == map[std::size_t(i)].key && sampler->getMinKey(i) == map[std::size_t(i)].low && sampler->getMaxKey(i) == map[std::size_t(i)].high);
    assert(pr->set_samples(track, dir).isNotEmpty());  // no samples there: an error, the instrument stays

    dir.deleteRecursively();
    return 0;
}
