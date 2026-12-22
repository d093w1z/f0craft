#include "recorder.hpp"

#include "dsp/pitch_tracker.hpp"
#include "session/session_take.hpp"

namespace f0craft::desk {

umds::Track listen(const float* x, std::size_t n, double rate) {
    dsp::PitchTracker tracker(dsp::pitch_config("melodic", std::uint32_t(rate)));
    const auto hop = tracker.config().hop_size;
    std::vector<session::HarpFrame> frames;
    dsp::PitchFrame fr{};
    for (std::size_t i = 0; i + hop <= n; i += hop) {
        if (!tracker.process(x + i, fr)) continue;
        session::HarpFrame f{};
        f.sample = fr.sample_index, f.rms_db = fr.rms_db, f.freq_hz = fr.freq_hz, f.midi_float = fr.midi_float, f.confidence = fr.confidence;
        f.pitched = fr.pitched, f.bands_db = fr.bands_db;
        if (f.pitched) f.cents = 100.0f * (fr.midi_float - std::round(fr.midi_float));
        frames.push_back(f);
    }
    return session::pitched_take(frames, {.sample_rate = std::uint32_t(rate)}, "melodic", hop);
}

Recorder::Recorder(Setup s) : juce::Thread("Recorder"), s_(std::move(s)), fifo_(int(s_.rate) * 4) {
    ring_.resize(std::size_t(fifo_.getTotalSize())), heard_.reserve(4096);
    if (s_.wav != juce::File()) {
        s_.wav.getParentDirectory().createDirectory(), s_.wav.deleteFile();
        std::unique_ptr<juce::OutputStream> out = s_.wav.createOutputStream();
        if (out) writer_ = juce::WavAudioFormat().createWriterFor(out, juce::AudioFormatWriterOptions{}.withSampleRate(s_.rate).withNumChannels(1).withBitsPerSample(24));
        if (!writer_) full_ = true;
    }
    startThread();
}

Recorder::~Recorder() { stopThread(10000); }

void Recorder::period(std::uint64_t t0, const float* in, int n, bool settled, std::int64_t at) noexcept {
    if (lost_.load(std::memory_order_relaxed) || full_.load(std::memory_order_relaxed) || done_.load(std::memory_order_relaxed)) return;
    if (!started_.load(std::memory_order_relaxed)) {
        if (!settled) return;
        s0_ = t0, p0_ = at;
        started_.store(true, std::memory_order_release);
    }
    if (writer_) {
        int a, as, b, bs;
        fifo_.prepareToWrite(n, a, as, b, bs);
        if (as + bs < n) { full_ = true; return; }  // the disk can't keep up: what came is kept, nothing out of time
        for (int i = 0; i < as; ++i) ring_[std::size_t(a + i)] = in ? in[i] : 0.0f;
        for (int i = 0; i < bs; ++i) ring_[std::size_t(b + i)] = in ? in[as + i] : 0.0f;
        fifo_.finishedWrite(as + bs);
    }
    length_.store(length_.load(std::memory_order_relaxed) + n, std::memory_order_release);
}

void Recorder::key(std::uint64_t at, std::uint8_t status, std::uint8_t d1, std::uint8_t d2) noexcept {
    if (started_.load(std::memory_order_acquire) && !done_.load(std::memory_order_relaxed)) keys_.push({at, status, d1, d2});
}

juce::String Recorder::trouble() const {
    if (full_) return "The disk is full or can't be written. Recording stopped; what was recorded is kept.";
    if (lost_) return "The sound card went away. Recording stopped; what was recorded is kept.";
    return {};
}

bool Recorder::drain() {
    for (Key k; keys_.pop(k);) heard_.push_back(k), wrote_keys_ = false;
    if (!writer_) return true;
    int a, as, b, bs;
    fifo_.prepareToRead(fifo_.getNumReady(), a, as, b, bs);
    const float* one = ring_.data() + a;
    const float* two = ring_.data() + b;
    const bool ok = (as == 0 || writer_->writeFromFloatArrays(&one, 1, as)) && (bs == 0 || writer_->writeFromFloatArrays(&two, 1, bs));
    fifo_.finishedRead(as + bs);
    return ok;
}

void Recorder::run() {
    for (std::int64_t flushed = 0; !threadShouldExit();) {
        wait(20);
        if (!drain()) full_ = true;
        if (const auto n = length_.load(std::memory_order_acquire); n - flushed < std::int64_t(s_.rate)) continue;
        flushed = length_.load(std::memory_order_acquire);
        // Once a second the files say how long they are: a crash loses at most that.
        if (writer_ && !writer_->flush()) full_ = true;
        if (wrote_keys_ || s_.mid == juce::File() || heard_.empty()) continue;
        juce::MidiMessageSequence seq;
        for (const auto& k : heard_)  // ticks of 1/1920 s: 960 a beat at 120 bpm, the file's own tempo
            seq.addEvent(juce::MidiMessage(k.status, k.d1, k.d2), double(k.at - s0_) / s_.rate * 1920);
        juce::MidiFile f;
        f.setTicksPerQuarterNote(960), f.addTrack(seq);
        const juce::TemporaryFile tmp(s_.mid);
        if (auto out = tmp.getFile().createOutputStream(); !out || !f.writeTo(*out)) { full_ = true; continue; }
        if (!tmp.overwriteTargetFileWithTemporary()) full_ = true;
        wrote_keys_ = true;
    }
    if (!drain()) full_ = true;
}

std::vector<Recorder::Span> Recorder::spans(std::int64_t first, std::int64_t length) const {
    const auto from = std::int64_t(std::llround(s_.from * s_.rate)), lf = std::int64_t(std::llround(s_.loop_from * s_.rate)), lt = std::int64_t(std::llround(s_.loop_to * s_.rate));
    const auto shortest = std::int64_t(s_.rate / 4);  // less is a stop just after the loop came round
    const auto end = first + length;
    std::vector<Span> out;
    const auto add = [&](std::int64_t lo, std::int64_t hi, int pass) { if ((lo = std::max({lo, first, from})) + shortest <= (hi = std::min(hi, end))) out.push_back({lo, hi, pass}); };
    if (lt <= lf) add(first, end, 0);
    else
        for (int j = 0; lf + j * (lt - lf) < end; ++j) add(lf + j * (lt - lf), lt + j * (lt - lf), j);
    return out;
}

std::int64_t Recorder::place(std::int64_t unwrapped, int pass) const {
    return unwrapped - pass * std::int64_t(std::llround((s_.loop_to - s_.loop_from) * s_.rate));
}

std::vector<te::Clip*> Recorder::keep(Project& p) {
    done_ = true;
    stopThread(10000);
    writer_.reset();  // the header says the whole length
    std::vector<te::Clip*> made;
    if (!started_.load(std::memory_order_acquire)) return made;
    const auto n = length_.load(std::memory_order_acquire);
    const auto sec = [&](std::int64_t x) { return te::TimePosition::fromSeconds(double(x) / s_.rate); };
    auto& ts = p.edit->tempoSequence;
    auto* um = &p.edit->getUndoManager();
    um->beginNewTransaction("Record");
    for (auto* t : p.tracks()) {
        if (!bool(t->state[juce::Identifier("f0_arm")])) continue;
        bool midi = false;
        for (auto* pl : t->pluginList) midi = midi || pl->isSynth();
        if (!midi && s_.wav != juce::File()) {
            const auto first = p0_ - s_.round_trip;  // the sound came in a round trip after what it played with
            const auto sp = spans(first, n);
            for (std::size_t i = 0; i < sp.size(); ++i) {
                const auto at = place(sp[i].from, sp[i].pass);
                auto c = t->insertWaveClip("Take " + juce::String(int(i) + 1), s_.wav,
                                           {{sec(at), sec(at + sp[i].to - sp[i].from)}, te::TimeDuration::fromSeconds(double(sp[i].from - first) / s_.rate)}, false);
                if (c) c->setMuted(i + 1 < sp.size()), made.push_back(c.get());
            }
        } else if (midi) {
            const auto first = p0_ - s_.out_latency;  // a key was played to what had been heard
            const auto sp = spans(first, n);
            struct Played { int pitch, velocity; std::int64_t from, to; };
            std::vector<Played> notes;
            std::array<std::pair<std::int64_t, int>, 128> open;
            open.fill({-1, 0});
            for (const auto& k : heard_) {
                const auto u = first + std::int64_t(k.at - s0_);
                const int kind = k.status & 0xF0, pitch = k.d1 & 0x7F;
                if (kind == 0x90 && k.d2 > 0) {
                    if (open[std::size_t(pitch)].first >= 0) notes.push_back({pitch, open[std::size_t(pitch)].second, open[std::size_t(pitch)].first, u});
                    open[std::size_t(pitch)] = {u, k.d2};
                } else if ((kind == 0x80 || kind == 0x90) && open[std::size_t(pitch)].first >= 0)
                    notes.push_back({pitch, open[std::size_t(pitch)].second, open[std::size_t(pitch)].first, u}), open[std::size_t(pitch)].first = -1;
            }
            for (int pitch = 0; pitch < 128; ++pitch)
                if (open[std::size_t(pitch)].first >= 0) notes.push_back({pitch, open[std::size_t(pitch)].second, open[std::size_t(pitch)].first, first + n});
            const auto early = std::int64_t(0.05 * s_.rate);  // a note a little before a take's start is its first
            if (notes.empty() && s_.wav != juce::File()) {  // no keys: written from what the microphone heard
                juce::WavAudioFormat wav;
                std::unique_ptr<juce::AudioFormatReader> r(wav.createReaderFor(s_.wav.createInputStream().release(), true));
                if (!r || r->lengthInSamples <= 0) continue;
                juce::AudioBuffer<float> b(1, int(r->lengthInSamples));
                r->read(&b, 0, b.getNumSamples(), 0, true, false);
                const auto heard = listen(b.getReadPointer(0), std::size_t(b.getNumSamples()), s_.rate);
                const auto sound0 = p0_ - s_.round_trip;
                const auto sp2 = spans(sound0, n);
                for (std::size_t i = 0; i < sp2.size(); ++i) {
                    const auto at = place(sp2[i].from, sp2[i].pass);
                    auto c = t->insertMIDIClip("Take " + juce::String(int(i) + 1), {sec(at), sec(at + sp2[i].to - sp2[i].from)}, nullptr);
                    if (!c) continue;
                    umds::Track part = heard;
                    part.track_id = c->itemID.toString().toStdString(), part.role = "melody";
                    std::erase_if(part.notes, [&](umds::Note& x) {
                        const std::int64_t u = sound0 + std::llround(x.start_sec * s_.rate);
                        if (u + early < sp2[i].from || u >= sp2[i].to) return true;
                        x.start_sec = double(place(std::max(u, sp2[i].from), sp2[i].pass)) / s_.rate;
                        x.duration_sec = std::min(x.duration_sec, double(sp2[i].to - std::max(u, sp2[i].from)) / s_.rate);
                        return false;
                    });
                    const double b0 = ts.toBeats(sec(at)).inBeats();
                    Project::fill(*c, part, [&](double s) { return ts.toBeats(te::TimePosition::fromSeconds(s)).inBeats() - b0; }, um);
                    c->setName("Take " + juce::String(int(i) + 1));
                    c->setMuted(i + 1 < sp2.size()), made.push_back(c.get());
                }
                continue;
            }
            for (std::size_t i = 0; i < sp.size(); ++i) {
                const auto at = place(sp[i].from, sp[i].pass);
                auto c = t->insertMIDIClip("Take " + juce::String(int(i) + 1), {sec(at), sec(at + sp[i].to - sp[i].from)}, nullptr);
                if (!c) continue;
                const double b0 = ts.toBeats(sec(at)).inBeats();
                const auto beat = [&](std::int64_t u) { return ts.toBeats(sec(place(u, sp[i].pass))).inBeats() - b0; };
                for (const auto& x : notes) {
                    if (x.from + early < sp[i].from || x.from + early >= sp[i].to) continue;
                    const auto lo = std::max(x.from, sp[i].from), hi = std::max(lo + 1, std::min(x.to, sp[i].to));
                    const double b = beat(lo);
                    auto tree = te::createValueTree(te::IDs::NOTE, te::IDs::p, x.pitch, te::IDs::b, b, te::IDs::l, beat(hi) - b, te::IDs::v, x.velocity, te::IDs::c, 0);
                    te::MidiNote note(tree);
                    umds::Note d;
                    d.note_id = juce::Uuid().toString().toStdString(), d.pitch_midi = x.pitch, d.velocity = x.velocity, d.source = "midi_input";
                    d.start_sec = double(place(lo, sp[i].pass)) / s_.rate, d.duration_sec = double(hi - lo) / s_.rate;
                    put_details(note, d);
                    c->getSequence().state.addChild(tree, -1, um);
                }
                c->setMuted(i + 1 < sp.size()), made.push_back(c.get());
            }
        }
    }
    return made;
}

}  // namespace f0craft::desk
