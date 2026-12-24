#include "export.hpp"

#include "listedit.hpp"

namespace f0craft::desk {

Exporting::Exporting(Project& p, ExportJob job, Done done) : p_(p), job_(std::move(job)), done_(std::move(done)) {
    const auto ext = ExportJob::extension(job_.format);
    if (job_.per_track) {
        juce::StringArray used;
        for (auto* t : job_.tracks) {
            auto name = juce::File::createLegalFileName(t->getName().trim());
            if (name.isEmpty()) name = "Track";
            for (int i = 2; used.contains(name, true); ++i) name = juce::File::createLegalFileName(t->getName().trim()) + " " + juce::String(i);
            used.add(name);
            pieces_.push_back({{t}, job_.dest.getChildFile(name + ext)});
        }
    } else {
        pieces_.push_back({job_.tracks, job_.dest});
    }
    juce::MessageManager::callAsync([alive = std::weak_ptr(alive_), this] { if (alive.lock()) next(); });
}

Exporting::~Exporting() {
    alive_.reset();
    render_.reset();  // cancels and waits
    if (writer_.joinable()) writer_.join();
}

float Exporting::progress() const {
    if (pieces_.empty()) return 1;
    const float piece = render_ ? render_->getProgress() : piece_progress_.load();
    return std::min(1.0f, (float(at_) + piece) / float(pieces_.size()));
}

void Exporting::cancel() {
    cancelled_ = true;
    if (render_) render_->cancel();
}

static juce::MidiFile midi_of(const te::Edit& e, const std::vector<te::AudioTrack*>& tracks, double from, double to) {
    const auto& tempo = e.tempoSequence;
    const auto from_t = te::TimePosition::fromSeconds(from);
    const double base = tempo.toBeats(from_t).inBeats(), tpq = 960;
    const auto ticks = [&](te::TimePosition t) { return std::max(0.0, std::round((tempo.toBeats(t).inBeats() - base) * tpq)); };
    juce::MidiFile mf;
    mf.setTicksPerQuarterNote(int(tpq));

    juce::MidiMessageSequence head;
    const auto& sig = tempo.getTimeSigAt(from_t);
    auto m = juce::MidiMessage::timeSignatureMetaEvent(sig.numerator, sig.denominator);
    head.addEvent(m, 0);
    head.addEvent(juce::MidiMessage::tempoMetaEvent(juce::roundToInt(60e6 / tempo.getBpmAt(from_t))), 0);
    for (int i = 0; i < tempo.getNumTempos(); ++i) {
        const auto* s = tempo.getTempo(i);
        const auto at = s->getStartTime().inSeconds();
        if (at > from && at < to) head.addEvent(juce::MidiMessage::tempoMetaEvent(juce::roundToInt(60e6 / s->getBpm())), ticks(s->getStartTime()));
    }
    mf.addTrack(head);

    for (auto* t : tracks) {
        juce::MidiMessageSequence seq;
        seq.addEvent(juce::MidiMessage::textMetaEvent(3, t->getName()), 0);
        for (auto* c : t->getClips()) {
            auto* mc = dynamic_cast<te::MidiClip*>(c);
            if (!mc) continue;
            const auto clip = mc->getPosition().time;
            for (auto* n : mc->getSequence().getNotes()) {
                const auto r = n->getEditTimeRange(*mc);
                const auto start = r.getStart().inSeconds();
                if (start < clip.getStart().inSeconds() || start >= clip.getEnd().inSeconds() || start < from || start >= to) continue;
                const auto end = std::min({r.getEnd().inSeconds(), clip.getEnd().inSeconds(), to});
                seq.addEvent(juce::MidiMessage::noteOn(1, n->getNoteNumber(), juce::uint8(std::clamp(n->getVelocity(), 1, 127))), ticks(r.getStart()));
                seq.addEvent(juce::MidiMessage::noteOff(1, n->getNoteNumber()), ticks(te::TimePosition::fromSeconds(end)));
            }
        }
        seq.sort();
        seq.updateMatchedPairs();
        mf.addTrack(seq);
    }
    return mf;
}

// The notes of the tracks in the stretch, as a score from its start.
static std::string score_in(const te::Edit& e, const std::vector<te::AudioTrack*>& tracks, const ExportJob& job) {
    const auto& tempo = e.tempoSequence;
    const auto from = te::TimePosition::fromSeconds(job.from);
    ScoreOptions o;
    o.bpm = tempo.getBpmAt(from);
    o.numerator = tempo.getTimeSigAt(from).numerator, o.denominator = tempo.getTimeSigAt(from).denominator;
    o.hide = job.hide, o.key = job.key;
    if (tracks.size() == 1) o.title = tracks[0]->getName().toStdString();
    std::vector<umds::Note> notes;
    for (auto* t : tracks)
        for (auto* c : t->getClips()) {
            auto* mc = dynamic_cast<te::MidiClip*>(c);
            if (!mc) continue;
            const auto clip = mc->getPosition().time;
            for (auto* n : mc->getSequence().getNotes()) {
                const auto r = n->getEditTimeRange(*mc);
                const auto start = r.getStart().inSeconds();
                if (start < clip.getStart().inSeconds() || start >= clip.getEnd().inSeconds() || start < job.from || start >= job.to) continue;
                auto x = note_of(*n, 0, o.bpm);
                x.start_sec = start - job.from;
                x.duration_sec = std::min({r.getEnd().inSeconds(), clip.getEnd().inSeconds(), job.to}) - start;
                notes.push_back(std::move(x));
            }
        }
    return notes_text(notes, job.format, o);
}

std::string notes_text(const std::vector<umds::Note>& notes, ExportJob::Format f, ScoreOptions o) {
    if (f == ExportJob::csv) return notes_csv(notes);
    if (f == ExportJob::f0c) return notes_f0c(notes);
    o.kind = f == ExportJob::musicxml ? ScoreOptions::musicxml : f == ExportJob::guitar_tab ? ScoreOptions::guitar_tab : f == ExportJob::note_names ? ScoreOptions::names : ScoreOptions::harmonica_tab;
    return score_of(notes, o).text;
}

void Exporting::next() {
    if (cancelled_) return piece_done({});
    const auto& piece = pieces_[at_];
    tmp_ = std::make_unique<juce::TemporaryFile>(piece.file);
    piece_progress_ = 0;
    const auto alive = std::weak_ptr(alive_);
    if (job_.format >= ExportJob::musicxml) {
        const bool ok = tmp_->getFile().replaceWithText(score_in(*p_.edit, piece.tracks, job_), false, false, "\n");
        piece_progress_ = 1;
        return piece_done(ok ? juce::String() : "Could not write " + piece.file.getFullPathName());
    }
    if (job_.format == ExportJob::midi) {
        writer_ = std::thread([this, alive, mf = midi_of(*p_.edit, piece.tracks, job_.from, job_.to), file = tmp_->getFile()] {
            bool ok = false;
            if (juce::FileOutputStream out(file); out.openedOk()) { ok = mf.writeTo(out); out.flush(); ok = ok && out.getStatus().wasOk(); }
            piece_progress_ = 1;
            juce::MessageManager::callAsync([this, alive, ok] {
                if (!alive.lock()) return;
                writer_.join();
                piece_done(ok ? juce::String() : "Could not write " + pieces_[at_].file.getFullPathName());
            });
        });
        return;
    }
    te::Renderer::Parameters r(*p_.edit);
    juce::Array<te::Track*> tracks;
    for (auto* t : piece.tracks) tracks.add(t);
    r.tracksToDo = te::toBitSet(tracks);
    r.destFile = tmp_->getFile();
    auto& formats = p_.engine.getAudioFileFormatManager();
    r.audioFormat = job_.format == ExportJob::flac ? formats.getFlacFormat() : formats.getWavFormat();
    r.bitDepth = 24;
    r.sampleRateForAudio = 48000;
    r.time = te::TimeRange(te::TimePosition::fromSeconds(job_.from), te::TimePosition::fromSeconds(job_.to));
    r.usePlugins = true;
    r.useMasterPlugins = true;
    r.canRenderInMono = false;
    r.checkNodesForAudio = false;
    // The render plays the edit's own plugins: without this, a note held when the last render or playback stopped
    // would still sound, and a tail still ring.
    for (auto* pl : te::getAllPlugins(*p_.edit, true)) pl->reset();
    render_ =te::EditRenderer::render(r, [this, alive](tl::expected<juce::File, std::string> res) {
        const juce::String error = res ? juce::String() : juce::String(res.error());
        juce::MessageManager::callAsync([this, alive, error] {
            if (!alive.lock()) return;
            render_.reset();
            piece_done(error);
        });
    });
}

void Exporting::piece_done(const juce::String& error) {
    auto e = cancelled_ ? juce::String("Cancelled") : error;
    if (e.isEmpty()) {
        if (tmp_->overwriteTargetFileWithTemporary()) written_.add(pieces_[at_].file);
        else e = "Could not write " + pieces_[at_].file.getFullPathName();
    }
    tmp_.reset();
    if (e.isEmpty() && ++at_ < pieces_.size()) return next();
    if (cancelled_) {
        for (const auto& f : written_) f.deleteFile();
        written_.clear();
    }
    finished_ = true;
    if (done_) done_(e, written_);
}

}  // namespace f0craft::desk
