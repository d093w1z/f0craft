// Files put in a project: a WAV starts where it is dropped, a MIDI file gives a track for each channel.
#include "project.hpp"

#include <cassert>

using namespace f0craft;
using namespace f0craft::desk;

int main() {
    const juce::ScopedJuceInitialiser_GUI juce_;
    te::Engine engine(std::make_unique<te::PropertyStorage>("f0craft-drop-test"), nullptr, std::make_unique<Behaviour>());
    auto pr = Project::empty(engine, 120);
    auto& p = *pr;
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("f0craft-drop-test");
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
    const double bar3 = 2 * 4 * 60.0 / 120;  // two bars of four beats at 120
    auto r = p.add_files({wav}, bar3);
    assert(r.was_empty && r.bad.empty() && r.tracks.size() == 1);
    assert(r.tracks[0]->getClips().size() == 1);
    assert(std::abs(r.tracks[0]->getClips()[0]->getPosition().getStart().inSeconds() - bar3) < 1e-6);

    const auto mid = dir.getChildFile("two.mid");
    mid.deleteFile();
    {
        juce::MidiMessageSequence seq;
        seq.addEvent(juce::MidiMessage::tempoMetaEvent(500000));
        seq.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f).withTimeStamp(2 * 480));
        seq.addEvent(juce::MidiMessage::noteOff(1, 60).withTimeStamp(3 * 480));
        seq.addEvent(juce::MidiMessage::noteOn(2, 64, 0.8f).withTimeStamp(3 * 480));
        seq.addEvent(juce::MidiMessage::noteOff(2, 64).withTimeStamp(4 * 480));
        juce::MidiFile f;
        f.setTicksPerQuarterNote(480);
        f.addTrack(seq);
        std::unique_ptr<juce::FileOutputStream> out(mid.createOutputStream());
        assert(f.writeTo(*out));
    }
    const auto bad = dir.getChildFile("broken.mid");
    bad.replaceWithText("not midi");
    r = p.add_files({mid, bad}, 0);
    assert(!r.was_empty && r.tracks.size() == 2 && r.bad.size() == 1 && r.bpm && std::abs(*r.bpm - 120) < 1e-6);
    const double first[]{2, 3};
    for (int i = 0; i < 2; ++i) {
        auto* c = dynamic_cast<te::MidiClip*>(r.tracks[std::size_t(i)]->getClips()[0]);
        assert(c && c->getSequence().getNotes().size() == 1);
        const double beat = p.edit->tempoSequence.toBeats(c->getPosition().getStart()).inBeats() + c->getSequence().getNotes()[0]->getStartBeat().inBeats();
        assert(std::abs(beat - first[i]) < 1e-6);
    }
    dir.deleteRecursively();
    return 0;
}
