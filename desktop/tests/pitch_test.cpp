// The recording moved by half steps at the same speed: a 440 Hz sine rendered offline, its pitch and length.
#include "export.hpp"

#include <cassert>
#include <cmath>
#include <cstdio>

using namespace f0craft::desk;

constexpr double kSec = 3;

static juce::AudioBuffer<float> render(Project& p, const juce::File& dest) {
    juce::String error;
    juce::Array<juce::File> out;
    Exporting x(p, {.tracks = {p.recording.get()}, .from = 0, .to = kSec * 2 + 1, .format = ExportJob::wav, .dest = dest},
                [&](juce::String e, juce::Array<juce::File> f) { error = e, out = f; });
    for (int i = 0; i < 600 && !x.finished(); ++i) juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
    assert(x.finished() && error.isEmpty() && out.size() == 1);
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r(formats.createReaderFor(out[0]));
    assert(r && r->sampleRate == 48000);
    juce::AudioBuffer<float> b(int(r->numChannels), int(r->lengthInSamples));
    r->read(&b, 0, b.getNumSamples(), 0, true, true);
    dest.deleteFile();
    return b;
}

// Seconds from the first to the last sound.
static double length(const juce::AudioBuffer<float>& b) {
    int first = -1, last = -1;
    for (int i = 0; i < b.getNumSamples(); ++i)
        if (std::abs(b.getSample(0, i)) > 0.05f) last = i, first = first < 0 ? i : first;
    return (last - first) / 48000.0;
}

// Upward zero crossings over the middle of the sound, interpolated.
static double frequency(const juce::AudioBuffer<float>& b) {
    int first = -1, last = -1;
    for (int i = 0; i < b.getNumSamples(); ++i)
        if (std::abs(b.getSample(0, i)) > 0.05f) last = i, first = first < 0 ? i : first;
    const int from = first + (last - first) / 4, to = last - (last - first) / 4;
    const float* s = b.getReadPointer(0);
    double t0 = -1, t1 = 0;
    int n = 0;
    for (int i = from; i < to; ++i)
        if (s[i] <= 0 && s[i + 1] > 0) {
            const double t = i + s[i] / (s[i] - s[i + 1]);
            if (t0 < 0) t0 = t; else t1 = t, ++n;
        }
    return n / ((t1 - t0) / 48000.0);
}

static double cents(double f, double want) { return 1200 * std::log2(f / want); }

int main() {
    const juce::ScopedJuceInitialiser_GUI juce_;
    te::Engine engine(std::make_unique<te::PropertyStorage>("f0craft-pitch-test"), nullptr, std::make_unique<Behaviour>());
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("f0craft-pitch-test-" + juce::String::toHexString(juce::Random().nextInt64()));
    assert(dir.createDirectory());
    const auto wav = dir.getChildFile("sine.wav");
    {
        juce::AudioBuffer<float> b(2, int(48000 * kSec));
        for (int i = 0; i < b.getNumSamples(); ++i) b.setSample(0, i, 0.5f * float(std::sin(2 * M_PI * 440 * i / 48000))), b.setSample(1, i, b.getSample(0, i));
        std::unique_ptr<juce::OutputStream> out = std::make_unique<juce::FileOutputStream>(wav);
        auto w = juce::WavAudioFormat().createWriterFor(out, juce::AudioFormatWriterOptions{}.withSampleRate(48000).withNumChannels(2).withBitsPerSample(24));
        assert(w && w->writeFromAudioSampleBuffer(b, 0, b.getNumSamples()));
    }
    auto p = Project::empty(engine, 120);
    p->add_recording(wav);
    const auto out = dir.getChildFile("out.wav");

    const auto plain = render(*p, out);
    const double len = length(plain);
    std::printf("plain: %.2f Hz, %.3f s\n", frequency(plain), len);
    assert(std::abs(cents(frequency(plain), 440)) < 5 && std::abs(len - kSec) < 0.1);

    const auto check = [&](int steps, double speed) {
        p->set_speed(speed), p->set_shift(steps);
        const auto b = render(*p, out);
        const double f = frequency(b), want = 440 * std::pow(2, steps / 12.0), l = length(b);
        std::printf("%+d at %.2f: %.2f Hz (%.1f cents), %.3f s\n", steps, speed, f, cents(f, want), l);
        assert(std::abs(cents(f, want)) < 5);
        assert(std::abs(l - len / speed) < 0.05 * len / speed);
    };
    check(3, 1);
    check(-5, 1);
    check(3, 0.5);

    p->set_speed(1), p->set_shift(0);
    const auto back = render(*p, out);
    assert(back.getNumSamples() == plain.getNumSamples());
    for (int c = 0; c < plain.getNumChannels(); ++c)
        for (int i = 0; i < plain.getNumSamples(); ++i) assert(back.getSample(c, i) == plain.getSample(c, i));

    p.reset();
    dir.deleteRecursively();
    return 0;
}
