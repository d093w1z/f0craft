// Effects: added and bypassed, a strip sounds as without them; their order is in the saved state; each is undoable.
#include "export.hpp"

#include <cassert>
#include <cmath>

using namespace f0craft::desk;

namespace {
double loudness(Project& p, te::AudioTrack& t, const juce::File& dir) {
    static int n = 0;
    juce::String error;
    juce::Array<juce::File> out;
    Exporting x(p, {.tracks = {&t}, .from = 0, .to = 2, .format = ExportJob::wav, .dest = dir.getChildFile("fx" + juce::String(++n) + ".wav")},
                [&](juce::String e, juce::Array<juce::File> f) { error = e, out = f; });
    for (int i = 0; i < 600 && !x.finished(); ++i) juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
    assert(x.finished() && error.isEmpty() && out.size() == 1);
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r(formats.createReaderFor(out[0]));
    assert(r);
    juce::AudioBuffer<float> b(int(r->numChannels), int(r->lengthInSamples));
    r->read(&b, 0, b.getNumSamples(), 0, true, true);
    double s = 0;
    for (int c = 0; c < b.getNumChannels(); ++c) s += double(b.getRMSLevel(c, 0, b.getNumSamples())) * b.getRMSLevel(c, 0, b.getNumSamples());
    return std::sqrt(s / b.getNumChannels());
}
}  // namespace

int main() {
    const juce::ScopedJuceInitialiser_GUI juce_;
    te::Engine engine(std::make_unique<te::PropertyStorage>("f0craft-effects-test"), nullptr, std::make_unique<Behaviour>());
    auto pr = Project::empty(engine, 120);
    pr->set_bpm(120);
    pr->add_midi_track("One");
    pr->parts[0].clip->setEnd(te::TimePosition::fromSeconds(4), false);
    pr->parts[0].clip->getSequence().addNote(69, te::BeatPosition(), te::BeatDuration::fromBeats(1), 100, 0, nullptr);
    auto& t = *pr->parts[0].track;
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("f0craft-effects-test-" + juce::String::toHexString(juce::Random().nextInt64()));
    assert(dir.createDirectory());

    const double plain = loudness(*pr, t, dir);
    assert(plain > 1e-3);

    for (int i = 0; i < Project::kEffects; ++i) assert(pr->add_effect(&t, Project::Effect(i)));
    auto fx = pr->effects_of(&t);
    assert(fx.size() == 5);
    for (auto* e : fx) pr->bypass_effect(*e, true);
    assert(std::abs(loudness(*pr, t, dir) - plain) < plain * 0.01);

    // Their parameters are there to set.
    auto* eq = fx[0];
    assert(eq->getNumAutomatableParameters() > 0);
    // The order: move the last first, and read it back from the saved state.
    pr->move_effect(&t, *fx[4], 0);
    const auto now = pr->effects_of(&t);
    assert(now[0] == fx[4] && now[1] == fx[0] && now[4] == fx[3]);
    const auto xml = pr->edit->state.toXmlString();
    assert(xml.indexOf("chorus") < xml.indexOf("4bandEq") && xml.indexOf("4bandEq") < xml.indexOf("compressor"));
    pr->undo();
    assert(pr->effects_of(&t)[0] == fx[0]);

    // Removed, and undone.
    pr->remove_effect(*fx[2]);
    assert(pr->effects_of(&t).size() == 4);
    pr->undo();
    assert(pr->effects_of(&t).size() == 5);
    pr->undo(), pr->undo(), pr->undo();  // the last of the bypasses
    assert(pr->effects_of(&t).size() == 5 && pr->effects_of(&t)[4]->isEnabled());

    // On the master too.
    assert(pr->add_effect(nullptr, Project::Effect::reverb));
    assert(pr->effects_of(nullptr).size() == 1 && pr->effects_of(&t).size() == 5);
    dir.deleteRecursively();
    return 0;
}
