// What the application knows and does, whatever is drawn of it: the web Studio's Studio.tsx and App.tsx
// without their pages. Message thread only.
#pragma once

#include "api.hpp"
#include "commands.hpp"
#include "engine.hpp"
#include "library.hpp"
#include "music.hpp"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <map>
#include <optional>
#include <set>

namespace f0craft::desk {

using nlohmann::json;

std::string text(const json& j, const char* key);  // "" if it isn't there
double number(const json& j, const char* key, double none = 0);
std::string fixed(double v, int places);  // 12.3
std::string clock(double sec);      // 1:07
std::string when(const std::string& iso, bool always_day = false);  // a time of the server's, as people here write it

struct Loop { double from = 0, to = 0; bool operator==(const Loop&) const = default; };  // to = 0: from here to the end

// A part as it is shown: a transcribed one with the song's chords and sections, or a drill.
struct Part {
    std::string id, role, instrument, provenance, algorithm;
    Notes notes;
    std::vector<umds::Chord> chords;
    std::vector<umds::Section> sections;
};
enum class Mark { hit, early, late, missed };
using Marks = std::map<std::string, Mark>;
Mark mark_of(const json& report_note);
Marks marks_of(const json& report);

struct Import {
    std::string key, filename, error;
    json job;  // null while the file uploads
    juce::Time started;
    bool cancelling = false;
    double progress() const { return number(job, "progress"); }
    std::string status() const;
};
inline const std::vector<std::pair<std::string, std::string>> kStages = {
    {"reading", "Reading the file"}, {"tempo", "Tempo and beats"}, {"separating", "Separating the instruments"}, {"splitting", "Splitting guitar and piano from the rest"},
    {"transcribing_bass", "Transcribing the bass"}, {"transcribing_guitar", "Transcribing the guitar"}, {"transcribing_piano", "Transcribing the piano"},
    {"transcribing_other", "Transcribing the other instruments"}, {"transcribing_vocals", "Transcribing the vocals"}, {"chords", "Chords, sections and meter"}};

struct Readout { std::string big, detail, cents, hz, state; bool faded = false; bool operator==(const Readout&) const = default; };

struct Command { std::string label, keys; std::function<void()> run; bool off = false; };

// What suits `kind` best, by the phone's rules (bestOctave, bestHarp): each part's octaves with the song moved by
// `steps`, the harmonica for the part `track`, and for guitar a capo with the key of its chord shapes.
struct Suggestion { std::map<std::string, int> octaves; std::string harp; std::optional<std::pair<int, std::string>> capo; };
Suggestion suggest(const umds::Document& d, const std::string& track, int steps, const std::string& kind, const std::string& key,
                   const std::string& layout = "richter");
std::vector<int> pitches_of(const umds::Track& t, int by);

class Model : juce::Timer, juce::AsyncUpdater {
public:
    struct Options { bool silent = false; std::string library, song; };
    explicit Model(const Options& o);
    ~Model() override;

    // What changed, for the parts of the window to draw themselves again.
    enum What { kSongs = 1, kPart = 2, kDock = 4, kTransport = 8, kShell = 16, kMarks = 32, kAll = 63 };
    std::function<void(int)> on_change;
    std::function<void(const std::string&)> on_toast;
    void changed(int what) { pending_ |= what, triggerAsyncUpdate(); }
    void toast(const std::string& s) { if (on_toast) on_toast(s); }
    Api& api() { return api_; }

    void frame();  // with every picture of the screen

    // --- the engine ---
    std::unique_ptr<juce::PropertiesFile> prefs;
    std::shared_ptr<const Telemetry> now;  // null: no engine
    std::vector<Telemetry::Key> pressed;   // keys since the last frame
    bool playing = false;
    std::optional<Readout> readout;
    std::string kind, key;  // the instrument
    std::string layout = "richter";  // the harmonica's: richter | overblow | chromatic (kHarpLayouts)
    void set_instrument(const std::string& kind, const std::string& key);
    void set_layout(const std::string& layout);
    bool first_start() const { return !prefs->getBoolValue("welcomed"); }  // once, until the welcome is finished
    void finish_welcome() { prefs->setValue("welcomed", true), prefs->saveIfNeeded(), changed(kShell); }
    void calibrate() { engine_->send("start_calibration"); }
    void choose_audio(const std::string& input, const std::string& output);
    std::string trouble() const { return engine_->trouble(); }
    const Project* project() const { return project_.get(); }  // what plays the song or the drill
    void apply_keys();  // what the preferences say about the keyboard's sound

    // --- the library ---
    std::vector<Entry> songs;
    bool songs_read = false, api_up = false;
    std::string library_error, away;
    std::string song_id;
    const Entry* song() const;  // the open one
    std::shared_ptr<const Song> doc;
    double opened_ms = 0;
    std::vector<const umds::Track*> parts() const;
    static std::string part_name(const umds::Track& t);
    std::string track_id;
    std::shared_ptr<const Part> part;  // as saved; or the drill
    std::vector<umds::Beat> beats;     // the song's
    double length() const { return doc && !drill ? doc->doc.metadata.duration_sec : 0; }
    struct Peaks { double per_sec = 0; std::vector<float> peaks; } peaks;
    std::string find;
    void open_song(const std::string& id);
    void show_part(const std::string& track);
    // --- the song fitted to the instrument, kept per song: the roll, the tab, the chords, the sound and the score follow ---
    int steps = 0;                       // half steps the whole song is moved by
    std::map<std::string, int> octaves;  // whole octaves a part is moved by, by its track
    int shift(const std::string& track) const;  // a part's half steps in all
    void set_fit(int steps, std::map<std::string, int> octaves);
    void use_suggestion();
    void hear(const std::string& track);  // the part alone as it is moved; again: stop
    std::string hearing;
    void reload_songs(bool song_too);  // after something was stored
    void rename(bool is_song, const std::string& id, const std::string& name, Api::Done done);
    void remove(bool is_song, const std::string& id, Api::Done done);
    void save_part(const Notes& notes, const std::vector<umds::Chord>& chords, const std::vector<umds::Section>& sections, Api::Done done);
    void export_midi(const std::string& what, const std::string& tracks = {}, double from = 0, double to = 0, const std::string& song = {});

    std::vector<Import> imports;
    std::string open_import;
    void import_file(const juce::File& f, bool as_song = false);
    void import_demo();
    void fetch_helper(bool models);  // offers the Python part, when this computer has none (helper.hpp)
    void remove_helper();
    void cancel_import(const std::string& key);
    void close_import(const std::string& key);

    // --- the transport ---
    Loop loop;
    bool repeat = false, click = false, count_in = true, own_pace = false;
    double click_bpm = 0, fade = 0, speed = 1;
    std::string backing;    // a track of the user's to play with a song that has no recording
    std::string preparing, message;  // message: what went wrong
    void stop_preparing() { ++asked_, preparing.clear(), changed(kShell | kTransport); }
    std::string blocked() const;  // why Play can't be pressed
    void set_loop(Loop l) { loop = l, changed(kTransport | kMarks); }
    void set_speed(double v);
    void set_fade(double v);
    void play(std::optional<Loop> region = {});
    void stop(std::optional<bool> stay = {});
    void toggle() { if (playing) stop(); else if (blocked().empty()) play(); }
    // On the armed tracks of the project, from the playhead or over the loop, after a bar of clicks if
    // the count-in is on. Again, or Stop, keeps it.
    void record();
    bool recording() const { return recorder_ != nullptr; }
    bool any_armed() const;  // a track of the project is armed for recording
    void jump(int direction);
    bool can_jump() const { return song() && !drill; }
    double bpm() const { return drill ? number(*drill, "tempo_bpm") : song() ? song()->bpm : 0; }
    double hide = 0;  // notes less sure than this are hidden: not shown, played or judged
    void set_hide(double v);
    const Notes& expected() const { return expected_; }  // what is played and judged
    bool edit = false;
    void set_edit(bool e) { edit = e, changed(kPart); }

    // --- takes and the coach ---
    struct Waiting { std::string id, label, state, detail; };  // scoring | failed | unheard
    std::vector<Waiting> waiting;
    std::vector<json> history;  // newest first
    std::string selected;
    std::map<std::string, json> reports, lessons;  // lessons: an object; the text "writing", or what went wrong
    std::optional<json> drill;  // loaded in the Studio in place of the part
    json progress;
    double difficulty = 2;
    enum Dock { takes, coach, progress_tab, mixer, fit } dock = takes;
    bool dock_open = true, browser_open = true;
    const json* row() const;  // the take selected
    const Marks* marks() const { return marks_.empty() ? nullptr : &marks_; }
    void select_take(const std::string& id);
    std::string label_of(const json& row) const;  // the name it was given, or its number
    std::string plain_label(const json& row) const;
    std::string how_of(const json& row) const;
    void write_lesson();
    void practise(const std::optional<json>& d);
    static bool is_drill(const std::string& track) { return track.starts_with("drill_"); }

    // --- projects: folders of the user's own, apart from the songs of the library ---
    bool own() const { return own_; }  // a project is open, not a song
    bool unsaved() const;
    // The open project's own history, `k` steps; transport, zoom and selection are not in it.
    void undo_project(int k = 1) { for (; k > 0 && own_ && project_ && project_->can_undo(); --k) project_->undo(); changed(kAll); }
    void redo_project(int k = 1) { for (; k > 0 && own_ && project_ && project_->can_redo(); --k) project_->redo(); changed(kAll); }
    std::string project_title() const;  // "Untitled" until it is saved
    std::vector<juce::File> recent() const;  // newest first, the ones still there
    // 1 save, 2 don't, 0 stay: asked once, before what would lose the work. Not set: no asking.
    std::function<void(std::function<void(int)>)> ask_unsaved;
    // A name for a project, from the user; the title says what for.
    std::function<void(const std::string& title, const std::string& initial, std::function<void(std::string)>)> ask_name;
    void leave(std::function<void()> go);  // go, once the open project is saved or let go
    void new_project();
    // A project with a sound track and a notes track, both armed, the click on at the tempo of the
    // transport, recording at once. Stop keeps it, saved, and opens the roll of its notes.
    void new_recording();
    std::function<void(te::MidiClip*)> open_roll;
    void open_project(const juce::File& folder);
    bool save_project();
    bool save_project_as(const std::string& name);
    void rename_project(const juce::File& folder, const std::string& name);
    void remove_project(const juce::File& folder);  // to the bin
    void project_from_song(const std::string& id);
    // A MIDI track of the open project, played along with and scored as a part of a song; null: no more.
    void practise_track(const te::AudioTrack* t);
    std::string practised;  // the track's id, while it is practised
    std::vector<Command> commands();
    std::function<void()> choose_file;  // asks for a file to import
    std::function<void()> choose_project;  // asks for a project's folder to open
    te::Engine& tracktion() { return *te_; }
    void scan_plugins();  // on a thread of its own (plugins.hpp)
    bool scanning_plugins() const { return scanning_; }

private:
    void timerCallback() override;
    void handleAsyncUpdate() override { const int w = std::exchange(pending_, 0); if (on_change) on_change(w); }
    void connected();
    void turn_to(const std::string& id);
    void came_up();
    void use_song(std::shared_ptr<const Song> s, bool fresh);
    void use_part();
    void load_fit();
    void use_marks();
    void load_history();
    void load_peaks();
    void load_progress();
    void keep_take(const json& take);
    void store_take(const std::string& id, json body, const std::string& song);
    void score_here(const std::string& id, const json& body);  // a take of a project's track, into its folder
    void load_takes();                                          // the project's
    umds::Track practised_part_;                                // as it was when the take began
    void keep_lesson(const std::string& session, json lesson);
    void poll_imports();
    void sync_calibration();
    std::optional<Readout> read_out() const;
    json mix() const;
    std::string hide_key() const { return "hide." + song_id + "." + track_id; }
    void own_project(std::unique_ptr<Project> p);         // it is the open one; null: the one playing now
    void close_project();                                 // back to a song, or to the empty one for the keys
    void remember(const juce::File& folder);
    bool own_ = false;
    std::string to_project_;  // a song to make a project from, once it is open
    void make_project();                                // for the song or the drill, if it hasn't one
    void load_sound(const std::string& path, bool play);  // the recording or a backing track, read off this thread
    void arrange(bool notes);                             // which part plays, what of it, how loud
    void roll(int n, int tries);                          // starts the jam once Tracktion plays
    void speed_at(std::uint64_t sample, int n);           // Tracktion to the new speed where the jam goes over

    const bool elsewhere_;
    std::filesystem::path library_;
    Api api_;
    std::unique_ptr<te::Engine> te_;
    std::thread scan_;
    std::atomic<bool> scanning_{false};
    std::unique_ptr<Project> project_;
    te::BandlimitedWaveLookupTables::Ptr waves_;  // the synths' tables, made once off this thread; no project before
    const void* made_from_ = nullptr;  // the doc or the drill's part the project was made of
    std::string sound_;                // the file the project's recording is of
    json starting_;                    // a jam waiting for Tracktion to play
    std::unique_ptr<Engine> engine_;
    std::unique_ptr<class Recorder> recorder_;
    void keep_recording(const std::string& why);  // the takes onto the tracks; why it stopped by itself
    bool fresh_recording_ = false;                // the recording is a New recording's
    std::uint32_t shown_at_ = 0;                  // when the notes heard so far were last shown
    void monitor();                                // whether the microphone is heard, by the armed tracks
    int pending_ = 0, opening_ = 0, asked_ = 0, speeding_ = 0, ticks_ = 0;
    Notes expected_;
    Marks marks_;
    std::set<std::string> seen_;
    std::map<std::string, std::string> drill_titles_;
    std::string calibration_seen_, output_seen_;
    double heard_at_ = 0, jumped_at_ = -1e9, jumped_to_ = 0;
    bool dock_after_ = false, muted_ = false, asking_up_ = false;
    std::shared_ptr<int> alive_ = std::make_shared<int>(0);  // answers that come after the end are dropped
};

}  // namespace f0craft::desk
