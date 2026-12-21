// Export: bars 3 to 10 of two tracks as WAV and as MIDI. The sound is as long as the stretch and its first note
// is at its start; the MIDI read back has the same beats and tempo.
#include "export.hpp"

#include <cassert>
#include <cmath>

using namespace f0craft::desk;

static void wait(const Exporting& x) {
    for (int i = 0; i < 600 && !x.finished(); ++i) juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
    assert(x.finished());
}

int main() {
    const juce::ScopedJuceInitialiser_GUI juce_;
    te::Engine engine(std::make_unique<te::PropertyStorage>("f0craft-render-test"), nullptr, std::make_unique<Behaviour>());
    const double bpm = 100;
    auto pr = Project::empty(engine, bpm);
    pr->set_bpm(bpm);
    pr->add_midi_track("Lead");
    pr->add_midi_track("Bass");
    const auto beats = [](double b) { return te::BeatPosition::fromBeats(b); };
    const auto len = [](double b) { return te::BeatDuration::fromBeats(b); };
    for (auto& part : pr->parts) part.clip->setEnd(te::TimePosition::fromSeconds(60), false);
    auto& lead = pr->parts[0].clip->getSequence();
    lead.addNote(72, beats(1), len(0.5), 100, 0, nullptr);  // before the stretch, long gone by its start
    lead.addNote(72, beats(8), len(1), 100, 0, nullptr);    // bar 3, beat 1
    lead.addNote(74, beats(20.5), len(2), 90, 0, nullptr);
    lead.addNote(76, beats(44), len(1), 100, 0, nullptr);   // after it
    auto& bass = pr->parts[1].clip->getSequence();
    bass.addNote(48, beats(12), len(4), 80, 0, nullptr);
    bass.addNote(43, beats(36), len(3.5), 80, 0, nullptr);

    const double from = 8 * 60 / bpm, to = 40 * 60 / bpm;  // bars 3 to 10 of 4/4
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("f0craft-render-test-" + juce::String::toHexString(juce::Random().nextInt64()));
    assert(dir.createDirectory());
    std::vector<te::AudioTrack*> two{pr->parts[0].track.get(), pr->parts[1].track.get()};

    {  // the sound
        juce::String error;
        juce::Array<juce::File> out;
        Exporting x(*pr, {.tracks = two, .from = from, .to = to, .format = ExportJob::wav, .dest = dir.getChildFile("song.wav")},
                    [&](juce::String e, juce::Array<juce::File> f) { error = e, out = f; });
        wait(x);
        assert(error.isEmpty() && out.size() == 1 && out[0].existsAsFile());
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> r(formats.createReaderFor(out[0]));
        assert(r);
        const double rate = r->sampleRate;
        assert(std::abs(double(r->lengthInSamples) - (to - from) * rate) <= rate / 1000);
        juce::AudioBuffer<float> b(int(r->numChannels), int(r->lengthInSamples));
        r->read(&b, 0, b.getNumSamples(), 0, true, true);
        int first = -1;
        for (int i = 0; i < b.getNumSamples() && first < 0; ++i)
            for (int c = 0; c < b.getNumChannels(); ++c)
                if (std::abs(b.getSample(c, i)) > 1e-5f) { first = i; break; }
        assert(first >= 0 && first < rate / 1000);
        assert(dir.getNumberOfChildFiles(juce::File::findFiles) == 1);  // nothing beside it
    }
    {  // the notes, one file per track
        juce::String error;
        juce::Array<juce::File> out;
        Exporting x(*pr, {.tracks = two, .from = from, .to = to, .format = ExportJob::midi, .per_track = true, .dest = dir},
                    [&](juce::String e, juce::Array<juce::File> f) { error = e, out = f; });
        wait(x);
        assert(error.isEmpty() && out.size() == 2);
        const std::vector<std::vector<std::pair<double, int>>> want{{{0, 72}, {12.5, 74}}, {{4, 48}, {28, 43}}};
        for (int k = 0; k < 2; ++k) {
            juce::FileInputStream in(out[k]);
            juce::MidiFile mf;
            assert(mf.readFrom(in));
            const double tpq = mf.getTimeFormat();
            juce::MidiMessageSequence tempos;
            mf.findAllTempoEvents(tempos);
            assert(tempos.getNumEvents() >= 1);
            assert(std::abs(60 / tempos.getEventPointer(0)->message.getTempoSecondsPerQuarterNote() - bpm) < 0.01);
            std::vector<std::pair<double, int>> got;
            for (int t = 0; t < mf.getNumTracks(); ++t)
                for (const auto* e : *mf.getTrack(t))
                    if (e->message.isNoteOn()) got.push_back({e->message.getTimeStamp() / tpq, e->message.getNoteNumber()});
            assert(got.size() == want[std::size_t(k)].size());
            for (std::size_t i = 0; i < got.size(); ++i)
                assert(std::abs(got[i].first - want[std::size_t(k)][i].first) < 1e-6 && got[i].second == want[std::size_t(k)][i].second);
        }
    }
    {  // cancelled: no file at all
        juce::String error;
        const auto f = dir.getChildFile("gone.flac");
        Exporting x(*pr, {.tracks = two, .from = 0, .to = 600, .format = ExportJob::flac, .dest = f}, [&](juce::String e, juce::Array<juce::File>) { error = e; });
        juce::MessageManager::getInstance()->runDispatchLoopUntil(100);
        x.cancel();
        wait(x);
        assert(error.isNotEmpty() && !f.exists());
        assert(dir.getNumberOfChildFiles(juce::File::findFiles) == 3);
    }
    pr.reset();
    dir.deleteRecursively();
    return 0;
}
