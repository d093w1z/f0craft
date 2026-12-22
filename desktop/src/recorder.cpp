#include "recorder.hpp"

#include "dsp/pitch_tracker.hpp"
#include "session/session_take.hpp"

#include <mutex>

namespace f0craft::desk {

namespace {
// The tracker hears everything above the noise of the sound card; cut() gates with the take in view.
dsp::PitchConfig open_config(double rate) {
    auto cfg = dsp::pitch_config("melodic", std::uint32_t(rate));
    cfg.gate_dbfs = -100;
    return cfg;
}
struct Ear {
    explicit Ear(double r) : rate(r), tracker(open_config(r)), hop(tracker.config().hop_size) {}
    bool hear(const float* x, session::HarpFrame& f) {  // exactly a hop
        dsp::PitchFrame fr{};
        if (!tracker.process(x, fr)) return false;
        f = {};
        f.sample = fr.sample_index, f.rms_db = fr.rms_db, f.freq_hz = fr.freq_hz, f.midi_float = fr.midi_float, f.confidence = fr.confidence;
        f.pitched = fr.pitched, f.bands_db = fr.bands_db;
        if (f.pitched) f.cents = 100.0f * (fr.midi_float - std::round(fr.midi_float));
        return true;
    }
    umds::Track cut(std::vector<session::HarpFrame> frames) const {
        // The gate follows the room: 12 dB over the quietest tenth of the take, so that a quiet instrument
        // is heard; never stricter than the tracker's own.
        float gate = dsp::pitch_config("melodic", std::uint32_t(rate)).gate_dbfs;
        if (frames.size() * hop >= std::size_t(rate)) {
            std::vector<float> level;
            level.reserve(frames.size());
            for (const auto& f : frames) level.push_back(f.rms_db);
            std::nth_element(level.begin(), level.begin() + std::ptrdiff_t(level.size() / 10), level.end());
            gate = std::clamp(level[level.size() / 10] + 12.0f, -70.0f, gate);
        }
        // Mains hum, a second or more at 50 or 60 Hz: nothing at or below it is taken for a note.
        float below = 0;
        for (const float mains : {50.0f, 60.0f}) {
            std::size_t n = 0;
            for (const auto& f : frames) n += f.pitched && f.rms_db >= gate && std::abs(1200 * std::log2(f.freq_hz / mains)) < 15;
            if (n * hop >= std::size_t(rate)) below = std::max(below, 1.25f * mains);
        }
        for (auto& f : frames)
            if (f.pitched && (f.rms_db < gate || f.freq_hz < below)) f.pitched = false, f.freq_hz = f.midi_float = f.cents = 0;
        auto take = session::pitched_take(frames, {.sample_rate = std::uint32_t(rate)}, "melodic", hop);

        const auto at = [&](double sec) {
            return std::lower_bound(frames.begin(), frames.end(), std::uint64_t(std::max(0.0, sec * rate)), [](const session::HarpFrame& f, std::uint64_t s) { return f.sample < s; });
        };
        const auto levels = [&](double from, double to) {  // the lowest and the highest
            std::pair<float, float> r{1e9f, -1e9f};
            for (auto i = at(from), e = at(to); i < e; ++i) r.first = std::min(r.first, i->rms_db), r.second = std::max(r.second, i->rms_db);
            return r;
        };
        const auto remake = [&](umds::Note& n, double from, double to) {  // as pitched_take makes a note, from its frames
            std::vector<const session::HarpFrame*> run;
            for (auto i = at(from), e = at(to); i < e; ++i) if (i->pitched) run.push_back(&*i);
            if (run.empty()) return;
            const auto median = [](std::vector<float> v) { std::nth_element(v.begin(), v.begin() + std::ptrdiff_t(v.size() / 2), v.end()); return v[v.size() / 2]; };
            std::vector<float> m;
            for (const auto* f : run) m.push_back(f->midi_float);
            const int pitch = int(std::lround(median(m)));
            double conf = 0;
            for (auto& x : m) x = (x - float(pitch)) * 100;
            for (const auto* f : run) conf += f->confidence;
            n.pitch_midi = pitch, n.cents_offset = std::clamp(double(median(m)), -50.0, 50.0), n.confidence = conf / double(run.size());
            n.start_sec = double(run.front()->sample) / rate, n.duration_sec = double(run.back()->sample - run.front()->sample + hop) / rate;
            n.pitch_contour.emplace();
            for (std::size_t i = 0; i < run.size(); i += 4)
                n.pitch_contour->push_back({double(run[i]->sample - run.front()->sample) / rate, run[i]->freq_hz, (run[i]->midi_float - float(pitch)) * 100.0});
        };
        // A dropout: the pitch was lost for a moment while the sound went on, and came back near it without
        // an attack. One note.
        std::vector<umds::Note> whole;
        for (auto& n : take.notes) {
            if (!whole.empty()) {
                auto& a = whole.back();
                const double end = a.start_sec + a.duration_sec, gap = n.start_sec - end;
                const auto before = levels(end - 0.05, end), between = levels(end, n.start_sec), onset = levels(n.start_sec, n.start_sec + 0.03);
                if (gap > 2.0 * double(hop) / rate && gap <= 0.1 && std::abs(a.pitch_midi - n.pitch_midi) <= 1 && between.first >= before.first - 6 &&
                    onset.second < std::min(before.first, between.first) + 6) {
                    remake(a, a.start_sec, n.start_sec + n.duration_sec);
                    continue;
                }
            }
            whole.push_back(std::move(n));
        }
        // A string still ringing from a note before, heard again once the note after it faded: it comes back
        // no louder than what it follows and only dies away. Not a note played.
        take.notes.clear();
        for (auto& n : whole) {
            const double end = n.start_sec + n.duration_sec;
            const auto onset = levels(n.start_sec, n.start_sec + 0.03), last = levels(end - 0.03, end), before = levels(n.start_sec - 0.05, n.start_sec);
            bool again = false;
            for (const auto& a : take.notes) again = again || (a.pitch_midi == n.pitch_midi && n.start_sec - (a.start_sec + a.duration_sec) < 1.0);
            if (again && take.notes.back().pitch_midi != n.pitch_midi && onset.second <= before.second && last.second <= onset.second - 3) continue;
            take.notes.push_back(std::move(n));
        }
        return take;
    }
    double rate;
    dsp::PitchTracker tracker;
    std::size_t hop;
};
bool keyed(const te::AudioTrack& t) {
    for (auto* pl : t.pluginList) if (pl->isSynth()) return true;
    return false;
}
const juce::Identifier kArm("f0_arm");
}  // namespace

umds::Track listen(const float* x, std::size_t n, double rate) {
    Ear ear(rate);
    std::vector<session::HarpFrame> frames;
    for (std::size_t i = 0; i + ear.hop <= n; i += ear.hop)
        if (session::HarpFrame f; ear.hear(x + i, f)) frames.push_back(f);
    return ear.cut(frames);
}

struct Recorder::Hearing {
    explicit Hearing(double rate) : ear(rate) { waiting.reserve(ear.hop), frames.reserve(1 << 16); }
    void feed(const float* x, int n) {  // writer thread
        for (int i = 0; i < n; ++i) {
            waiting.push_back(x[i]);
            if (waiting.size() < ear.hop) continue;
            if (session::HarpFrame f; ear.hear(waiting.data(), f)) { const std::lock_guard g(lock); frames.push_back(f); }
            waiting.clear();
        }
    }
    Ear ear;
    std::vector<float> waiting;
    std::mutex lock;
    std::vector<session::HarpFrame> frames;
};

Recorder::Recorder(Setup s) : juce::Thread("Recorder"), s_(std::move(s)), fifo_(int(s_.rate) * 4) {
    ring_.resize(std::size_t(fifo_.getTotalSize())), heard_.reserve(4096);
    if (s_.notes && s_.wav != juce::File()) hearing_ = std::make_unique<Hearing>(s_.rate);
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
    if (started_.load(std::memory_order_acquire) && !done_.load(std::memory_order_relaxed)) keys_.push({at, status, d1, d2}), keyed_.store(keyed_.load(std::memory_order_relaxed) || ((status & 0xF0) == 0x90 && d2 > 0), std::memory_order_relaxed);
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
    if (hearing_) hearing_->feed(one, as), hearing_->feed(two, bs);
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
    if (!showed_) um->beginNewTransaction("Record");  // else it began with the notes shown: one step with them
    if (shown_) shown_->removeFromParent(), shown_ = nullptr;
    for (auto* t : p.tracks()) {
        if (!bool(t->state[kArm])) continue;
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

bool Recorder::show(Project& p) {
    if (!hearing_ || !started_.load(std::memory_order_acquire) || done_ || s_.loop_to > s_.loop_from) return false;
    std::vector<session::HarpFrame> frames;
    {
        const std::lock_guard g(hearing_->lock);
        if (hearing_->frames.size() == shown_frames_ && !(shown_ && keyed_)) return false;
        frames = hearing_->frames;
    }
    shown_frames_ = frames.size();
    te::AudioTrack* track = nullptr;
    if (!keyed_)
        for (auto* t : p.tracks()) {
            if (!bool(t->state[kArm]) || !keyed(*t)) continue;
            bool other = false;
            for (auto* c : t->getClips()) other = other || c != shown_.get();
            if (!other) { track = t; break; }
        }
    auto* um = &p.edit->getUndoManager();
    if (!showed_) um->beginNewTransaction("Record"), showed_ = true;
    if (shown_) shown_->removeFromParent(), shown_ = nullptr;
    if (!track) return true;
    const auto sound0 = p0_ - s_.round_trip, from = std::max(sound0, std::int64_t(std::llround(s_.from * s_.rate)));
    const auto end = sound0 + length_.load(std::memory_order_acquire);
    if (end <= from) return true;
    const auto sec = [&](std::int64_t x) { return te::TimePosition::fromSeconds(double(x) / s_.rate); };
    auto part = hearing_->ear.cut(frames);
    std::erase_if(part.notes, [&](umds::Note& x) {
        const std::int64_t u = sound0 + std::llround(x.start_sec * s_.rate);
        if (u + std::int64_t(0.05 * s_.rate) < from) return true;
        x.start_sec = double(std::max(u, from)) / s_.rate;
        return false;
    });
    auto c = track->insertMIDIClip("Hearing", {sec(from), sec(end)}, nullptr);
    if (!c) return true;
    part.track_id = "hearing", part.role = "melody";
    auto& ts = p.edit->tempoSequence;
    const double b0 = ts.toBeats(sec(from)).inBeats();
    Project::fill(*c, part, [&](double s) { return ts.toBeats(te::TimePosition::fromSeconds(s)).inBeats() - b0; }, nullptr);
    c->setName("Hearing"), c->setMuted(true);  // the sound is heard already
    shown_ = c.get();
    return true;
}

std::unique_ptr<Project> recording_project(te::Engine& e, double bpm, const juce::File& projects) {
    auto p = Project::empty(e, bpm);
    auto sound = p->add_audio_track("Sound"), notes = p->add_midi_track("Notes");
    for (auto* c : juce::Array<te::Clip*>(notes->getClips())) c->removeFromParent();  // the empty clip a new track comes with: written from the sound
    p->set_arm(*sound, true), p->set_arm(*notes, true);
    p->edit->clickTrackEnabled = true;
    const auto name = "Recording " + juce::Time::getCurrentTime().formatted("%Y-%m-%d %H-%M");
    auto f = Project::folder_for(projects, name);
    for (int n = 2; f.exists(); ++n) f = Project::folder_for(projects, name + " " + juce::String(n));
    p->save_to(f);
    return p;
}

te::MidiClip* keep_recording_project(Project& p, Recorder& r) {
    te::MidiClip* notes = nullptr;
    for (auto* c : r.keep(p)) if (auto* m = dynamic_cast<te::MidiClip*>(c)) notes = m;
    p.edit->clickTrackEnabled = false;
    p.save();
    return notes;
}

}  // namespace f0craft::desk
