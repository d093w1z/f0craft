// A stretch of some tracks of a project to WAV, FLAC or MIDI files. The sound is as the mixer has it.
#pragma once

#include "project.hpp"
#include "scores.hpp"

#include <atomic>
#include <thread>

namespace f0craft::desk {

struct ExportJob {
    enum Format { wav, flac, midi, musicxml, harmonica_tab, guitar_tab, note_names, csv, f0c };
    std::vector<te::AudioTrack*> tracks;
    double from = 0, to = 0;  // edit seconds
    Format format = wav;
    bool per_track = false;
    double hide = 0;        // for a score: notes less sure than this are left out
    std::string key = "C";  // of the harmonica, for its tab
    juce::File dest;  // one file: that file; one per track: a folder, each file named after its track
    static const char* extension(Format f) { return f == wav ? ".wav" : f == flac ? ".flac" : f == midi ? ".mid" : f == musicxml ? ".musicxml" : f == csv ? ".csv" : f == f0c ? ".f0c" : ".txt"; }
};

// The file of a format that is text (MusicXML, a tab, note names, CSV, .f0c), of notes timed from its start.
std::string notes_text(const std::vector<umds::Note>& notes, ExportJob::Format f, ScoreOptions o);

// Starts on the message thread, runs on others. `done` comes on the message thread, with the files written or
// why not. Cancelled or failed, no file is left: each is written beside its place and moved there when whole.
// Deleting it cancels.
class Exporting {
public:
    using Done = std::function<void(juce::String error, juce::Array<juce::File> written)>;
    Exporting(Project& p, ExportJob job, Done done);
    ~Exporting();
    float progress() const;  // 0 to 1
    void cancel();
    bool finished() const { return finished_; }

private:
    struct Piece { std::vector<te::AudioTrack*> tracks; juce::File file; };
    void next();
    void piece_done(const juce::String& error);
    Project& p_;
    ExportJob job_;
    Done done_;
    std::vector<Piece> pieces_;
    std::size_t at_ = 0;
    std::unique_ptr<juce::TemporaryFile> tmp_;
    std::shared_ptr<te::EditRenderer::Handle> render_;
    std::thread writer_;
    std::atomic<float> piece_progress_{0};
    juce::Array<juce::File> written_;
    bool finished_ = false, cancelled_ = false;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

}  // namespace f0craft::desk
