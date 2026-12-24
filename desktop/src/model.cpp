#include "model.hpp"

#include "BinaryData.h"
#include "helper.hpp"
#include "os.hpp"
#include "plugins.hpp"
#include "practice.hpp"
#include "recorder.hpp"

#include <algorithm>
#include <cmath>
#include <ctime>

namespace f0craft::desk {

namespace {
constexpr double kOnTimeMs = 30, kChordOnTimeMs = 100;  // a strum takes time, and so does hearing which chord it is
constexpr double kHoldMs = 800;                         // the last note stays up, dimmed, through short gaps
double ms() { return juce::Time::getMillisecondCounterHiRes(); }
std::string cents(double c) { return (c >= 0 ? "+" : "−") + fixed(std::abs(c), 0) + " ¢"; }
}  // namespace

std::string text(const json& j, const char* k) {
    if (!j.is_object()) return {};
    const auto it = j.find(k);
    return it != j.end() && it->is_string() ? it->get<std::string>() : "";
}
double number(const json& j, const char* k, double none) {
    if (!j.is_object()) return none;
    const auto it = j.find(k);
    return it != j.end() && it->is_number() ? it->get<double>() : none;
}
std::string fixed(double v, int places) { return places ? juce::String(v, places).toStdString() : std::to_string(std::lround(v)); }  // String gives every digit for 0 places
std::string clock(double s) {
    const int n = int(std::max(0.0, s));
    return std::to_string(n / 60) + (n % 60 < 10 ? ":0" : ":") + std::to_string(n % 60);
}
std::string when(const std::string& iso, bool always_day) {
    const bool zone = iso.ends_with("Z") || iso.find('+') != std::string::npos;
    const auto t = juce::Time::fromISO8601(juce::String(zone ? iso : iso + "Z")), now = juce::Time::getCurrentTime();
    const bool today = t.getDayOfYear() == now.getDayOfYear() && t.getYear() == now.getYear();
    return t.formatted(today && !always_day ? "%H:%M" : "%-d %b, %H:%M").toStdString();
}

Mark mark_of(const json& n) {
    if (text(n, "status") == "missed") return Mark::missed;
    const double off = number(n, "timing_offset_ms"), near = text(n, "symbol").empty() ? kOnTimeMs : kChordOnTimeMs;
    return std::abs(off) <= near ? Mark::hit : off > 0 ? Mark::late : Mark::early;
}
Marks marks_of(const json& report) {
    // A looped take carries the pass (n_0003#2). The pass with the most notes played is drawn, so a last one cut short doesn't hide the rest.
    std::map<int, std::vector<const json*>> passes;
    if (!report.is_object() || !report.contains("notes")) return {};
    for (const auto& n : report["notes"]) {
        const auto id = text(n, "ref_note_id");
        const auto at = id.find('#');
        passes[at == std::string::npos ? 1 : std::atoi(id.c_str() + at + 1)].push_back(&n);
    }
    const std::vector<const json*>* best = nullptr;
    long most = -1;
    for (const auto& [k, list] : passes)
        if (const long hits = std::count_if(list.begin(), list.end(), [](const json* n) { return text(*n, "status") == "matched"; }); hits > most) most = hits, best = &list;
    Marks out;
    if (best) for (const auto* n : *best) { const auto id = text(*n, "ref_note_id"); out[id.substr(0, id.find('#'))] = mark_of(*n); }
    return out;
}
std::string Import::status() const {
    if (!error.empty()) return "Import failed";
    if (job.is_null()) return "Uploading";
    if (text(job, "state") == "queued") return "Waiting for the import before it";
    std::string stage = "Starting";
    for (const auto& [k, name] : kStages) if (k == text(job, "stage")) stage = name;
    return stage + ", " + std::to_string(std::lround(progress() * 100)) + "%";
}

// --- the beginning ------------------------------------------------------------------------------

Model::Model(const Options& o) : elsewhere_(Api::elsewhere()), library_(o.library.empty() ? library_file() : std::filesystem::path(o.library)), api_(true) {
    juce::PropertiesFile::Options p;
    p.applicationName = o.silent ? "desktop-test" : "desktop", p.filenameSuffix = ".settings", p.osxLibrarySubFolder = "Application Support", p.millisecondsBeforeSaving = 1000;
    p.folderName = ".config/f0craft";  // from the home folder
    prefs = std::make_unique<juce::PropertiesFile>(p);
    kind = profile(prefs->getValue("instrument", "harmonica").toStdString()).kind, key = prefs->getValue("key", "C").toStdString();
    for (const auto& [l, name] : kHarpLayouts) if (prefs->getValue("layout") == l) layout = l;
    count_in = prefs->getBoolValue("countIn", true), fade = prefs->getDoubleValue("fade", 0);
    const std::weak_ptr<int> alive = alive_;
    const auto later = [this, alive](auto f) { juce::MessageManager::callAsync([alive, f] { if (!alive.expired()) f(); }); };
    te_ = std::make_unique<te::Engine>(std::make_unique<te::PropertyStorage>(o.silent ? "f0craft-desktop-test" : "f0craft-desktop"), nullptr, std::make_unique<Behaviour>());
    plugins::use(*te_);
    engine_ = std::make_unique<Engine>(Engine::Options{
        .sound = te_.get(), .silent = o.silent, .takes = (Api::data() / "takes-waiting-desktop").string(),
        .input = prefs->getValue("audioInput").toStdString(), .output = prefs->getValue("audioOutput").toStdString(),
        .connected = [this, later] { later([this] { connected(); }); },
        .result = [this, later](json r) { later([this, r] {
            const auto action = text(r, "action");
            const bool ok = r.value("ok", true);
            if (action == "set_audio_devices" && !ok) return toast("Could not switch the audio device: " + text(r, "detail"));
            if (ok || action == "set_instrument" || action == "set_speed") return;
            message = juce::String(action).replaceCharacter('_', ' ').toStdString() + ": " + text(r, "detail"), changed(kShell);
        }); },
        .take = [this, later](json t) { later([this, t = std::make_shared<json>(std::move(t))] { keep_take(*t); }); }});
    // Seconds to make, at the start: while they are made, songs open without their project.
    juce::Thread::launch([this, later, rate = te_->getDeviceManager().getSampleRate()] {
        auto w = te::BandlimitedWaveLookupTables::getLookupTables(rate);
        later([this, w] {
            waves_ = w, make_project();
            if (doc && !to_project_.empty() && to_project_ == doc->entry.id) own_project(nullptr);
            changed(kTransport);
        });
    });
    reload_songs(false);
    open_song(o.song.empty() ? prefs->getValue("song").toStdString() : o.song);
    startTimer(1000);
}
Model::~Model() {
    if (scan_.joinable()) plugins::stop(*te_), scan_.join();
    if (recorder_) keep_recording({});
    stopTimer(), cancelPendingUpdate(), prefs->saveIfNeeded();
}

void Model::scan_plugins() {
    if (scanning_) return;
    if (scan_.joinable()) scan_.join();
    scanning_ = true;
    scan_ = std::thread([this] { plugins::scan(*te_), scanning_ = false; });
}

void Model::connected() {
    engine_->send("set_instrument", {{"kind", kind}, {"key", key}, {"layout", layout}});
    engine_->send("send_takes");  // played before, and not stored yet
    calibration_seen_.clear();
    changed(kAll);
}

void Model::timerCallback() {
    ++ticks_;
    engine_->look_at_devices();
    if (!api_up && !std::exchange(asking_up_, true))
        api_.get("/jobs", [this, alive = std::weak_ptr(alive_)](const Api::Answer& a) {
            if (alive.expired()) return;
            asking_up_ = false;
            if (!a.ok()) return;
            api_up = true;
            for (const auto& j : a.body)
                if (std::none_of(imports.begin(), imports.end(), [&](const Import& i) { return i.key == text(j, "job_id"); }))
                    imports.push_back({text(j, "job_id"), text(j, "filename"), "", j, juce::Time::fromISO8601(juce::String(text(j, "created_at")))});
            came_up();
        });
    if (ticks_ % 3 == 0 && (!library_error.empty() || !away.empty())) reload_songs(false);
    poll_imports();
}
void Model::came_up() {
    calibration_seen_.clear();
    reload_songs(false), load_history(), load_peaks(), load_progress();
    changed(kAll);
}

void Model::set_instrument(const std::string& k, const std::string& harp) {
    kind = k, key = harp;
    prefs->setValue("instrument", juce::String(k)), prefs->setValue("key", juce::String(harp));
    engine_->send("set_instrument", {{"kind", kind}, {"key", key}, {"layout", layout}});
    changed(kAll);
}
void Model::set_layout(const std::string& l) {
    layout = l;
    prefs->setValue("layout", juce::String(l));
    engine_->send("set_instrument", {{"kind", kind}, {"key", key}, {"layout", layout}});
    changed(kAll);
}
void Model::choose_audio(const std::string& in, const std::string& out) {
    prefs->setValue("audioInput", juce::String(in)), prefs->setValue("audioOutput", juce::String(out));
    engine_->send("set_audio_devices", {{"input", in}, {"output", out}});
}

// --- every frame --------------------------------------------------------------------------------

void Model::frame() {
    const auto before = now;
    now = engine_->now(), pressed = engine_->pressed();
    if (!before != !now) changed(kAll);
    const bool on = (now && now->state != "stopped") || ((own_ && practised.empty()) || !hearing.empty()) && project_ && project_->playing();
    if (recorder_)
        if (const auto why = recorder_->trouble(); why.isNotEmpty() || !on) keep_recording(why.toStdString()), project_->stop();
    if (const auto t = juce::Time::getMillisecondCounter(); recorder_ && project_ && t - shown_at_ > 500) shown_at_ = t, recorder_->show(*project_);  // the notes heard so far
    monitor();
    if (on != playing) {
        playing = on;
        if (playing) message.clear(), dock_after_ = !own_ && dock_open, dock_open = (own_ || !hearing.empty()) && dock_open;  // a song's roll gets the lower panel's room; a project keeps its mixer
        else if (hearing.clear(); dock_after_) dock_open = true;
        if (!playing && project_ && starting_.is_null()) project_->stop();  // the jam came to its end
        changed(kAll);
    }
    auto next = read_out();
    if (next) heard_at_ = ms();
    else if (readout && ms() - heard_at_ < kHoldMs) next = readout, next->faded = true;
    readout = next;
    if (!now) return;
    sync_calibration();
    const auto out = now->outputs ? now->output_port.substr(0, now->output_port.find(':')) : "";
    if (!out.empty() && out != output_seen_) {
        if (!output_seen_.empty()) toast("Now playing to " + out);  // a headset plugged in, say
        output_seen_ = out;
    }
    if (now->muted && !muted_) toast("The engine muted its output: the mix went invalid or ran away. Play again to unmute; if it repeats, close F0Craft and start it again.");
    muted_ = now->muted;
}

std::optional<Readout> Model::read_out() const {
    if (!now) return std::nullopt;
    if (kind == "keyboard") {
        if (now->keys.empty()) return std::nullopt;
        std::vector<int> held;
        for (const auto& k : now->keys) held.push_back(k.note);
        std::sort(held.begin(), held.end());
        std::string names;
        for (const int n : held) names += (names.empty() ? "" : " ") + note_name(n);
        const auto chord = chord_name(held);
        const bool bent = std::abs(now->bend_cents) >= 1;
        std::string detail = chord ? names : "";
        if (now->pedal) detail += detail.empty() ? "pedal down" : ", pedal down";
        return Readout{chord.value_or(names), detail, bent ? cents(now->bend_cents) : "", "", bent ? "bend" : "stable"};
    }
    if (kind == "chords") {
        if (!now->chord) return std::nullopt;
        const auto& c = *now->chord;
        std::string tones;
        for (const int n : chord_tones(c.root, c.quality)) tones += (tones.empty() ? "" : " ") + pitch_class(n);
        if (c.other_confidence > 0.25 && c.other_confidence > c.confidence / 2) tones += ", or " + pretty_chord(c.other);
        return Readout{pretty_chord(c.symbol), tones, "", "", c.confidence < 0.5 ? "transition" : "stable"};
    }
    if (!now->input || !now->input->pitched) return std::nullopt;
    const auto& a = *now->input;
    const int m = int(std::lround(a.midi));
    const auto off = cents(a.cents), hz = fixed(a.hz, 1) + " Hz";
    if (kind == "harmonica") {
        if (!a.harp) return Readout{note_name(m), "not on this harp", off, hz, "unpitched"};
        const auto& h = *a.harp;
        auto how = note_name(m) + ", " + (h.draw ? "draw" : "blow");
        if (h.bend < 0) how += ", " + std::to_string(-h.bend) + " semitone bend";
        if (h.bend > 0) how += layout == "chromatic" ? ", slide in" : h.draw ? ", overdraw" : ", overblow";
        if (h.ambiguous) how += h.guided ? " (the hole the part expects)" : " (or the same pitch elsewhere)";
        return Readout{harp_tab({h.hole, h.draw, h.bend}, layout), how, off, hz, a.state};
    }
    std::string detail = std::abs(a.cents) < 10 ? "in tune" : fixed(std::abs(a.cents), 0) + " cents " + (a.cents > 0 ? "sharp" : "flat");
    if (kind == "guitar") {
        detail.clear();
        const auto all = guitar_positions(m);
        for (std::size_t i = 0; i < std::min<std::size_t>(3, all.size()); ++i)
            detail += (i ? ", or " : "") + ("string " + std::to_string(all[i].first)) + (all[i].second ? " fret " + std::to_string(all[i].second) : " open");
        if (detail.empty()) detail = "below the low E string";
    }
    return Readout{note_name(m), detail, off, hz, a.state};
}

// A calibration belongs to the devices it was made with: a new one is stored, and one stored for these is used.
void Model::sync_calibration() {
    const auto& c = now->calibration;
    if (!api_up || c.device.empty()) return;
    const auto sign = c.uid + ":" + c.state + ":" + fixed(c.ms, 3);
    if (sign == calibration_seen_) return;
    calibration_seen_ = sign;
    changed(kShell);
    if (c.state == "done" && c.source == "measured")
        api_.ask("PUT", "/hardware/calibration", {{"device_uid", c.uid}, {"device_name", c.device}, {"sample_rate", int(now->sample_rate)}, {"buffer_size", now->buffer}, {"input_latency_offset_ms", c.ms}}, nullptr);
    else if (c.state == "uncalibrated")
        api_.get("/hardware/calibration?device_uid=" + escaped(c.uid), [this, alive = std::weak_ptr(alive_), sr = now->sample_rate](const Api::Answer& a) {
            if (!alive.expired() && a.ok()) engine_->send("set_calibration", {{"round_trip_samples", std::lround(number(a.body, "input_latency_offset_ms") * sr / 1000)}});
        });
}

// --- the library --------------------------------------------------------------------------------

const Entry* Model::song() const {
    if (!open_import.empty()) return nullptr;
    const auto it = std::find_if(songs.begin(), songs.end(), [&](const Entry& e) { return e.id == song_id; });
    return it == songs.end() ? nullptr : &*it;
}

void Model::reload_songs(bool song_too) {
    const auto got = [this, song_too](std::vector<Entry> list) {
        const bool had = song() != nullptr;
        songs = std::move(list), songs_read = true, library_error.clear();
        changed(kSongs | kPart | kTransport);
        if (song_too || (song() && (!had || !doc))) open_song(song_id);
    };
    if (elsewhere_) {
        api_.get("/songs", [this, got, alive = std::weak_ptr(alive_)](const Api::Answer& a) {
            if (alive.expired()) return;
            away = a.away;
            if (!a.ok()) return library_error = a.status ? a.error : "The library is on your server, and the part of F0Craft that asks it is still starting.", changed(kSongs);
            std::vector<Entry> list;
            for (const auto& s : a.body) list.push_back({text(s, "song_id"), text(s, "title"), text(s, "audio_path"), text(s, "artist"), text(s, "source_type"), text(s, "musical_key"), number(s, "bpm")});
            got(std::move(list));
        });
        return;
    }
    std::error_code e;
    if (!std::filesystem::exists(library_, e)) return songs_read = true, changed(kSongs);  // the server makes it, or the first import
    try { got(desk::songs(library_)); } catch (const std::exception& x) { library_error = x.what(), changed(kSongs); }
}

static void put_notes(te::MidiClip& clip, const Notes& notes, double bpm) {  // the notes heard, in place of the clip's
    auto& list = clip.getSequence();
    for (int i = list.state.getNumChildren(); --i >= 0;)
        if (list.state.getChild(i).hasType(te::IDs::NOTE)) list.state.removeChild(i, nullptr);
    for (const auto& n : notes) {
        auto tree = te::createValueTree(te::IDs::NOTE, te::IDs::p, n->pitch_midi, te::IDs::b, n->start_sec * bpm / 60, te::IDs::l, n->duration_sec * bpm / 60,
                                        te::IDs::v, n->velocity.value_or(90), te::IDs::c, 0);
        te::MidiNote note(tree);
        put_details(note, *n);
        list.state.addChild(tree, -1, nullptr);
    }
}
void Model::turn_to(const std::string& id) {  // nothing of the song before stays
    const bool other = id != song_id;
    if (other) doc = nullptr, part = nullptr, drill.reset(), selected.clear(), history.clear(), peaks = {}, progress = nullptr, marks_.clear();
    song_id = id;
    if (other) load_fit();
}
void Model::load_fit() {
    const auto j = json::parse(prefs->getValue(juce::String("fit." + song_id)).toStdString(), nullptr, false);
    steps = j.is_object() ? j.value("steps", 0) : 0, octaves.clear();
    if (j.is_object() && j.contains("octaves") && j["octaves"].is_object())
        for (const auto& [k, v] : j["octaves"].items()) if (v.is_number_integer()) octaves[k] = v.get<int>();
}
int Model::shift(const std::string& track) const {
    if (drill || own_) return 0;
    const auto it = octaves.find(track);
    return steps + 12 * (it == octaves.end() ? 0 : it->second);
}
void Model::set_fit(int s, std::map<std::string, int> o) {
    std::erase_if(o, [](const auto& x) { return x.second == 0; });
    steps = s, octaves = std::move(o);
    const auto k = juce::String("fit." + song_id);
    if (steps == 0 && octaves.empty()) prefs->removeValue(k);
    else prefs->setValue(k, juce::String(json{{"steps", steps}, {"octaves", octaves}}.dump()));
    use_part();
}
std::vector<int> pitches_of(const umds::Track& t, int by) {
    std::vector<int> out;
    for (const auto& n : t.notes) out.push_back(n.pitch_midi + by);
    return out;
}
Suggestion suggest(const umds::Document& d, const std::string& track, int steps, const std::string& kind, const std::string& key,
                   const std::string& layout) {
    Suggestion s{{}, key, std::nullopt};
    if (kind == "harmonica")
        for (const auto& t : d.tracks) if (t.track_id == track) s.harp = best_harp(pitches_of(t, steps), key, layout);
    for (const auto& t : d.tracks)
        if (t.role != "user_take" && !Model::is_drill(t.track_id) && !t.notes.empty()) s.octaves[t.track_id] = best_octave(pitches_of(t, steps), kind, s.harp, layout);
    if (kind == "guitar" && d.global_analysis.key) s.capo = capo_for(d.global_analysis.key->root, d.global_analysis.key->mode, steps);
    return s;
}
void Model::use_suggestion() {
    if (!doc) return;
    auto s = suggest(doc->doc, track_id, steps, kind, key, layout);
    for (auto& [t, o] : s.octaves) o = std::clamp(o, -kMaxOctave, kMaxOctave);
    if (s.harp != key) set_instrument(kind, s.harp);
    set_fit(steps, s.octaves);
}
void Model::hear(const std::string& track) {
    if (playing || !hearing.empty()) return hearing.clear(), stop();
    const umds::Track* t = nullptr;
    if (doc && !own_ && !drill) for (const auto& x : doc->doc.tracks) if (x.track_id == track) t = &x;
    if (!t || !now) return;
    make_project();
    if (!project_) return;
    Notes notes;
    for (const auto& n : t->notes) notes.push_back(std::make_shared<umds::Note>(moved(n, shift(track))));
    for (auto& p : project_->parts) {
        const bool it = p.clip->getName().toStdString() == track;
        p.track->setMute(!it);
        if (it) put_notes(*p.clip, notes, project_->bpm);
    }
    if (project_->recording) project_->recording->setMute(true);
    project_->stop(), project_->set_speed(speed), project_->sound_from(0);
    project_->play(loop.from);
    hearing = track, changed(kAll);
}
void Model::open_song(const std::string& id) {
    if (own_) return leave([this, id] { close_project(), open_song(id); });
    const bool fresh = id != song_id || !doc;
    open_import.clear();
    turn_to(id), message.clear();
    prefs->setValue("song", juce::String(id));
    changed(kAll);
    const auto* e = song();
    if (!e) return;
    const auto from = ms();
    const std::weak_ptr<int> alive = alive_;
    const auto done = [this, alive, fresh, from, n = ++opening_](std::shared_ptr<const Song> s, const std::string& wrong) {
        if (alive.expired() || n != opening_) return;
        if (!s) return message = "This song can't be opened: " + wrong, changed(kShell);
        use_song(std::move(s), fresh);
        opened_ms = ms() - from;
    };
    if (elsewhere_)
        api_.get("/songs/" + id + "?contours=false&takes=false", [done, entry = *e](const Api::Answer& a) {
            if (!a.ok()) return done(nullptr, a.error);
            try {
                auto s = std::make_shared<Song>(Song{entry, a.body.get<umds::Document>()});
                std::erase_if(s->doc.tracks, [](const auto& t) { return is_drill(t.track_id); });
                done(s, "");
            } catch (const std::exception& x) { done(nullptr, x.what()); }
        });
    else
        juce::Thread::launch([done, entry = *e, file = library_] {
            std::shared_ptr<const Song> s;
            std::string wrong;
            try { s = std::make_shared<Song>(desk::song(file, entry, false)); } catch (const std::exception& x) { wrong = x.what(); }
            juce::MessageManager::callAsync([done, s, wrong] { done(s, wrong); });
        });
}

void Model::use_song(std::shared_ptr<const Song> s, bool fresh) {
    doc = std::move(s);
    beats.clear();
    for (const auto& t : doc->doc.tracks) if (!t.beats.empty()) { beats = t.beats; break; }
    if (fresh) {
        const auto all = parts();
        const auto with = [&](auto is) { const auto it = std::find_if(all.begin(), all.end(), is); return it == all.end() ? nullptr : *it; };
        const auto* melody = with([](const auto* t) { return t->instrument == "vocals"; });
        if (!melody) melody = with([](const auto* t) { return t->role == "melody"; });
        if (!melody && !all.empty()) melody = all[0];
        track_id = melody ? melody->track_id : "";
        loop = {}, backing.clear(), drill.reset(), click_bpm = std::round(doc->entry.bpm);
        load_history(), load_peaks(), load_progress();
    }
    use_part();
    make_project();
    if (!to_project_.empty() && to_project_ == doc->entry.id && project_) own_project(nullptr);  // else when the tables are ready
}

// --- the project: Tracktion plays the song ------------------------------------------------------

void Model::apply_keys() {
    if (project_) project_->hear_keys(prefs->getBoolValue("hearKeys", true), float(prefs->getDoubleValue("keysDb", -6)));
}

void Model::make_project() {
    if (!waves_) return;  // made when they are
    const void* of = drill ? static_cast<const void*>(part.get()) : doc.get();
    if (own_ || (of == made_from_ && project_)) return;
    if (project_) project_->stop();
    engine_->ears().follow(nullptr);
    project_.reset(), sound_.clear(), starting_ = nullptr, made_from_ = of;
    if (!of) return project_ = Project::empty(*te_), apply_keys();  // the keyboard sounds with nothing open
    if (drill && !part) return;
    if (drill) {
        project_ = Project::empty(*te_, number(*drill, "tempo_bpm", 100));
        project_->add_midi_track("Drill");
        double end = 0;
        for (const auto& n : part->notes) end = std::max(end, n->start_sec + n->duration_sec);
        project_->parts[0].clip->setEnd(te::TimePosition::fromSeconds(2 * (end + 2)), false);  // long enough at half speed
    } else project_ = Project::from_song(*te_, *doc);
    apply_keys();
    project_->edit->setCountInMode(te::Edit::CountIn::twoBar);  // Tracktion then starts as early as a bar of clicks needs
    if (!drill && !doc->entry.audio_path.empty()) load_sound(doc->entry.audio_path, false);  // likely to be played
}

void Model::load_sound(const std::string& path, bool then_play) {
    sound_ = path, preparing = "Reading the recording…", changed(kShell | kTransport);
    const auto folder = juce::File((Api::data() / "recordings-desktop").string());
    const auto read = [this, alive = std::weak_ptr(alive_), folder, made = made_from_, then_play, n = ++asked_](const std::string& file, std::string wrong) {
        juce::Thread::launch([=] {
            juce::File wav;
            std::string why = wrong;
            if (why.empty()) try { wav = Project::decoded(file, folder); } catch (const std::exception& x) { why = x.what(); }
            juce::MessageManager::callAsync([=, this] {
                if (alive.expired() || made != made_from_ || !project_) return;
                if (n == asked_) preparing.clear(), changed(kShell | kTransport);
                if (!why.empty()) return sound_.clear(), message = "Could not read the recording: " + why, changed(kShell);
                if (project_->recording) project_->edit->deleteTrack(project_->recording.get()), project_->recording = nullptr;
                project_->add_recording(wav);
                arrange(false);
                if (then_play && n == asked_) play();
            });
        });
    };
    if (!elsewhere_ || path != (song() ? song()->audio_path : "")) return read(path, "");
    api_.ask("POST", "/recording", {{"audio_path", path}}, [read](const Api::Answer& a) { read(text(a.body, "audio_path"), a.ok() ? "" : a.error); });  // from the server
}

void Model::arrange(bool notes) {
    if (!project_ || !part) return;
    const auto m = mix();
    const auto db = [](const json& gain) { return float(gain.get<double>() > 0 ? 20 * std::log10(gain.get<double>()) : -100); };
    for (auto& p : project_->parts) {
        const bool mine = drill || p.clip->getName().toStdString() == part->id;
        p.track->setMute(!mine);
        if (!mine) continue;
        if (auto* v = p.track->getVolumePlugin()) v->setVolumeDb(-12 + db(m["part"]));
        if (notes) put_notes(*p.clip, expected_, project_->bpm);  // the part's, as moved, but for those hidden
    }
    if (project_->recording) {
        project_->recording->setMute(false);
        if (auto* v = project_->recording->getVolumePlugin()) v->setVolumeDb(db(m["recording"]));
    }
}

void Model::roll(int n, int tries) {
    if (n != asked_ || starting_.is_null()) return;
    if (!engine_->ears().rolling()) {
        if (tries > 0) juce::Timer::callAfterDelay(2, [this, alive = std::weak_ptr(alive_), n, tries] { if (!alive.expired()) roll(n, tries - 1); });
        else starting_ = nullptr, project_->stop(), message = "The sound card isn't playing", changed(kShell);
        return;
    }
    engine_->send("start_jam", std::exchange(starting_, nullptr));  // on Tracktion's clock: Ears places it
}

std::vector<const umds::Track*> Model::parts() const {
    std::vector<const umds::Track*> out;
    if (doc) for (const auto& t : doc->doc.tracks) if (t.role != "user_take" && !is_drill(t.track_id) && !t.notes.empty()) out.push_back(&t);
    return out;
}
std::string Model::part_name(const umds::Track& t) {
    static const std::map<std::string, std::string> stem = {{"vocals", "Vocals"}, {"bass", "Bass"}, {"guitar", "Guitar"}, {"piano", "Piano"}, {"other", "Other instruments"}};
    const auto it = stem.find(t.instrument);
    if (it == stem.end()) return t.track_id;
    return it->second + ", transcribed" + (t.algorithm == "htdemucs+basic_pitch" ? " by Basic Pitch" : t.algorithm == "htdemucs+pyin" ? " by pitch tracker" : "");
}
void Model::show_part(const std::string& t) { track_id = t, use_part(); }

void Model::use_part() {
    auto p = std::make_shared<Part>();
    if (drill) {
        const auto& t = (*drill)["track"];
        p->id = text(t, "track_id"), p->role = "drill", p->instrument = kind, p->provenance = "algorithmic", p->algorithm = "tutor";
        for (const auto& n : t["notes"]) {
            umds::Note x;
            x.note_id = text(n, "note_id"), x.pitch_midi = int(number(n, "pitch_midi")), x.start_sec = number(n, "start_sec"), x.duration_sec = number(n, "duration_sec"), x.source = "f0craft_tutor";
            p->notes.push_back(std::make_shared<umds::Note>(std::move(x)));
        }
        hide = 0;
    } else if (own_) {
        const te::AudioTrack* found = nullptr;
        if (project_) for (auto* x : project_->tracks()) if (x->itemID.toString().toStdString() == practised) found = x;
        if (!found) return practised.clear(), part = nullptr, expected_.clear(), changed(kAll);
        const auto t = part_of(*project_, *found);
        *p = {t.track_id, t.role, t.instrument, t.provenance, t.algorithm.value_or(""), {}, {}, {}};
        for (const auto& n : t.notes) p->notes.push_back(std::make_shared<umds::Note>(n));
        hide = prefs->getDoubleValue(juce::String(hide_key()), 0);
    } else {
        const umds::Track *t = nullptr, *lanes = nullptr;
        if (doc)
            for (const auto& x : doc->doc.tracks) {
                if (x.track_id == track_id) t = &x;
                if (!lanes && (!x.chords.empty() || !x.sections.empty() || !x.beats.empty())) lanes = &x;
            }
        if (!t) return part = nullptr, expected_.clear(), changed(kAll);
        *p = {t->track_id, t->role, t->instrument, t->provenance, t->algorithm.value_or(""), {}, t->chords, t->sections};
        if (lanes && t->chords.empty() && t->sections.empty()) p->chords = lanes->chords, p->sections = lanes->sections;  // studied over the song's own
        for (auto& c : p->chords) c = moved(std::move(c), steps);  // as it will be played
        p->notes.reserve(t->notes.size());
        for (const auto& n : t->notes) p->notes.push_back(std::make_shared<umds::Note>(moved(n, shift(t->track_id))));
        hide = prefs->getDoubleValue(juce::String(hide_key()), 0);
    }
    std::stable_sort(p->notes.begin(), p->notes.end(), [](const auto& a, const auto& b) { return a->start_sec < b->start_sec; });
    part = p, expected_ = surer(part->notes, hide);
    use_marks();
    changed(kAll);
}
void Model::set_hide(double v) {
    hide = v, prefs->setValue(juce::String(hide_key()), v);
    if (part) expected_ = surer(part->notes, hide);
    changed(kMarks);
}

void Model::load_peaks() {
    const auto* s = song();
    if (!s || s->audio_path.empty() || !api_up) return;
    api_.get("/songs/" + song_id + "/peaks", [this, alive = std::weak_ptr(alive_), id = song_id](const Api::Answer& a) {
        if (alive.expired() || id != song_id || !a.ok()) return;
        peaks = {number(a.body, "per_sec"), a.body["peaks"].get<std::vector<float>>()};
        changed(kMarks);
    });
}
void Model::rename(bool is_song, const std::string& id, const std::string& name, Api::Done done) {
    if (!is_song && own_ && project_) {  // a take of the project, in its folder
        for (auto& h : history)
            if (text(h, "session_id") == id) {
                h["title"] = name.empty() ? json() : json(name);
                auto all = h;
                all["report"] = reports[id];
                desk::keep_take(project_->folder(), all);
            }
        return changed(kDock), done(Api::Answer{.status = 200});
    }
    api_.ask("PATCH", (is_song ? "/songs/" : "/sessions/") + id, {{"title", name}}, [this, alive = std::weak_ptr(alive_), is_song, done](const Api::Answer& a) {
        if (alive.expired()) return;
        if (a.ok()) { if (is_song) reload_songs(false); else load_history(); }
        done(a);
    });
}
void Model::remove(bool is_song, const std::string& id, Api::Done done) {
    if (!is_song && own_ && project_) {
        project_->folder().getChildFile("takes").getChildFile(juce::File::createLegalFileName(id) + ".json").deleteFile();
        std::erase_if(history, [&](const json& h) { return text(h, "session_id") == id; });
        if (selected == id) selected.clear(), marks_.clear();
        return changed(kDock | kMarks), done(Api::Answer{.status = 200});
    }
    api_.ask("DELETE", (is_song ? "/songs/" : "/sessions/") + id, nullptr, [this, alive = std::weak_ptr(alive_), is_song, id, done](const Api::Answer& a) {
        if (alive.expired()) return;
        done(a);
        if (!a.ok()) return;
        if (drill) practise({});  // the drill that was open may be gone too
        if (is_song) { if (id == song_id) open_song(""); reload_songs(false); }
        else { if (id == selected) select_take(""); load_history(), load_progress(); }
    });
}
void Model::save_part(const Notes& notes, const std::vector<umds::Chord>& chords, const std::vector<umds::Section>& sections, Api::Done done) {
    std::map<std::string, int> pitch;
    for (const auto& n : part->notes) pitch[n->note_id] = n->pitch_midi;
    auto list = json::array();
    const int by = shift(part->id);  // back to where it is written
    for (const auto& n : notes) {
        json j = moved(*n, -by);
        const auto it = pitch.find(n->note_id);
        if (it != pitch.end() && it->second == n->pitch_midi) j.erase("pitch_contour");  // not read here: the server keeps its own
        list.push_back(std::move(j));
    }
    auto written = chords;
    for (auto& c : written) c = moved(std::move(c), drill || own_ ? 0 : -steps);
    api_.ask("PATCH", "/songs/" + song_id + "/tracks/" + part->id, {{"notes", std::move(list)}, {"chords", written}, {"sections", sections}},[this, alive = std::weak_ptr(alive_), done](const Api::Answer& a) {
        if (alive.expired()) return;
        done(a);
        if (a.ok()) reload_songs(true);
    });
}
void Model::export_midi(const std::string& what, const std::string& tracks, double from, double to, const std::string& which) {
    std::string q;
    if (!tracks.empty()) q += "tracks=" + escaped(tracks);
    if (to > 0) q += (q.empty() ? "" : "&") + std::string("from_sec=") + fixed(from, 3) + "&to_sec=" + fixed(to, 3);
    const auto id = which.empty() ? song_id : which;
    const auto it = std::find_if(songs.begin(), songs.end(), [&](const Entry& e) { return e.id == id; });
    const auto title = juce::File::createLegalFileName(juce::String::fromUTF8(it == songs.end() ? "song" : it->title.c_str()));
    api_.get("/songs/" + id + "/export.mid" + (q.empty() ? "" : "?" + q), [this, alive = std::weak_ptr(alive_), what, title](const Api::Answer& a) {
        if (alive.expired()) return;
        if (!a.ok()) return toast("Could not export: " + a.error);
        auto folder = juce::File::getSpecialLocation(juce::File::userHomeDirectory).getChildFile("Downloads");
        if (!folder.isDirectory()) folder = juce::File::getSpecialLocation(juce::File::userHomeDirectory);
        const auto f = folder.getNonexistentChildFile(title.isEmpty() ? "song" : title, ".mid");
        toast(f.replaceWithData(a.bytes.data(), a.bytes.size()) ? what + " exported as MIDI: " + f.getFullPathName().toStdString() : "Could not write " + f.getFullPathName().toStdString());
    });
}

// --- imports ------------------------------------------------------------------------------------

void Model::import_file(const juce::File& f, bool as_song) {
    const auto name = f.getFileName().toStdString();
    const bool recording = !f.hasFileExtension("mid;midi;xml;musicxml;mxl");
    if (!elsewhere_ && ((!api_up && !Api::can_start()) || (Api::helped() && recording && !helper::ready(helper::Part::models)))) return fetch_helper(recording);
    if (!api_up) return toast(Api::can_start() ? "The library is still starting. Try again in a moment." : "Importing needs the F0Craft server, which isn't on this computer.");
    const bool attach = !as_song && song() && f.hasFileExtension("mid;midi");  // a MIDI file adds parts to the open song
    const auto key = "upload-" + juce::Uuid().toString().toStdString();
    if (!attach) imports.push_back({key, name, "", nullptr, juce::Time::getCurrentTime()}), open_import = key, changed(kAll);
    api_.upload(f, attach ? song_id : "", [this, alive = std::weak_ptr(alive_), key, name, attach, f, as_song](const Api::Answer& a) {
        if (alive.expired()) return;
        if (as_song) f.deleteFile();
        const auto it = std::find_if(imports.begin(), imports.end(), [&](const Import& i) { return i.key == key; });
        if (!a.ok()) {
            if (attach) message = "Could not add " + name + ": " + a.error, changed(kShell);
            else if (it != imports.end()) it->error = a.error, changed(kSongs | kPart);
            return;
        }
        if (const auto job = text(a.body, "job_id"); !job.empty()) {
            if (it != imports.end()) it->job = {{"job_id", job}, {"state", "queued"}, {"progress", 0}};
            return changed(kSongs | kPart);
        }
        const bool shown = open_import == key || attach;
        if (it != imports.end()) imports.erase(it);
        if (open_import == key) open_import.clear();
        if (shown) turn_to(text(a.body, "song_id")), doc = nullptr, part = nullptr;
        reload_songs(shown);
        if (attach) toast("Added the parts from " + name);
    });
}
void Model::import_demo() {
    const auto f = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("Demo - First steps.mid");
    if (f.replaceWithData(BinaryData::demo_mid, BinaryData::demo_midSize)) import_file(f, true);
}
void Model::cancel_import(const std::string& key) {
    for (auto& i : imports)
        if (i.key == key && !i.job.is_null()) {
            i.cancelling = true, changed(kPart);
            api_.ask("POST", "/jobs/" + text(i.job, "job_id") + "/cancel", nullptr, [this, alive = std::weak_ptr(alive_), key](const Api::Answer& a) {
                if (alive.expired() || a.ok()) return;
                for (auto& x : imports) if (x.key == key) x.cancelling = false;
                toast("Could not cancel: " + a.error), changed(kPart);
            });
        }
}
void Model::close_import(const std::string& key) {
    std::erase_if(imports, [&](const Import& i) { return i.key == key; });
    open_import.clear(), changed(kAll);
}
void Model::poll_imports() {
    for (const auto& i : imports) {
        if (const auto s = text(i.job, "state"); s != "queued" && s != "running") continue;
        api_.get("/jobs/" + text(i.job, "job_id"), [this, alive = std::weak_ptr(alive_), key = i.key](const Api::Answer& a) {
            if (alive.expired() || !a.ok()) return;
            const auto it = std::find_if(imports.begin(), imports.end(), [&](const Import& x) { return x.key == key; });
            if (it == imports.end()) return;
            const auto state = text(a.body, "state"), name = it->filename;
            const bool shown = open_import == key;
            if (state == "cancelled" || state == "done") {
                imports.erase(it);
                if (shown) open_import.clear();
                toast(state == "done" ? name + " is ready to study" : "Import of " + name + " cancelled");
                if (state == "done") {
                    if (shown) turn_to(text(a.body, "song_id")), doc = nullptr, part = nullptr;
                    reload_songs(shown);
                }
            } else {
                it->job = a.body;
                if (state == "failed") it->error = text(a.body, "error").empty() ? "The analysis failed." : text(a.body, "error");
            }
            changed(kSongs | (shown ? kPart | kDock : 0));
        });
    }
}

// --- the transport ------------------------------------------------------------------------------

std::string Model::blocked() const {
    if (!now) { const auto t = trouble(); return t.empty() ? "Starting the sound…" : t; }
    if (own_) return project_ ? preparing : "Opening the project…";
    if (!song()) return "Choose a song.";
    if (!drill && !part) return doc ? "This song has no part to play along with." : "Opening the song…";
    return preparing;
}
json Model::mix() const {
    const bool two = song() && !song()->audio_path.empty();
    return {{"recording", two ? std::cos(fade * M_PI / 2) : 1}, {"part", two ? std::sin(fade * M_PI / 2) : 1}};  // equal power: the middle is as loud as either end
}

void Model::play(std::optional<Loop> region) {
    if (own_ && project_ && blocked().empty() && practised.empty()) return project_->play();  // a project just plays: no take, no score
    if (own_ && !practised.empty()) use_part();  // as the roll has it now
    if ((!own_ && !song()) || !part || !blocked().empty()) return;
    const auto r = region.value_or(loop);
    message.clear();
    hearing.clear();
    const auto guide = kind == "harmonica" ? harp_expected(expected_, key, shift(track_id) == 0, layout) : json::array();
    make_project();
    if (!project_) return;
    // The song plays in Tracktion; the jam has the clicks, the count-in and the take, on Tracktion's clock.
    json jam;
    double from = 0, clicks = 0;  // clicks: the bpm of the count-in, 0 for none
    int bar = 4;                  // beats of the count-in: a bar of the song's meter
    if (drill) {
        double end = 0;
        for (const auto& n : part->notes) end = std::max(end, n->start_sec + n->duration_sec);
        const double tempo = number(*drill, "tempo_bpm", 100);
        jam = {{"duration_sec", end + 60 / tempo}, {"metronome_enabled", true}, {"bpm", tempo}, {"playback_rate", speed}, {"expected", guide},
               {"tag", {{"kind", "drill"}, {"song_id", song_id}, {"track_id", part->id}, {"title", text(*drill, "title")}}}};
        clicks = tempo;
        project_->loop(0, 0);
    } else if (own_) {  // a track of the project: the project is the backing
        if (expected_.empty()) return message = "This track has no notes to play", changed(kShell);
        const double len = std::max(project_->length(), project_->edit->getLength().inSeconds() * project_->speed()), tempo = project_->bpm;
        if (const int n = project_->edit->tempoSequence.getTimeSigAt(te::TimePosition()).numerator.get(); n >= 1 && n <= 16) bar = n;
        jam = {{"duration_sec", len}, {"loop_start_sec", r.from}, {"loop_end_sec", r.to}, {"loop", repeat && r.to > 0}, {"playback_rate", speed}, {"beats_per_bar", bar},
               {"metronome_enabled", click && tempo > 0}, {"count_in", count_in && tempo > 0}, {"bpm", tempo}, {"expected", guide},
               {"tag", {{"kind", "project"}, {"song_id", ""}, {"track_id", part->id}, {"mode", own_pace ? "dtw_practice" : "jam_sync"}, {"min_confidence", hide}}}};
        from = r.from, clicks = count_in ? tempo : 0;
        project_->loop(repeat && r.to > 0 ? r.from : 0, repeat && r.to > 0 ? r.to : 0);
        practised_part_ = {.track_id = part->id, .role = part->role, .instrument = part->instrument, .provenance = part->provenance,
                           .algorithm = part->algorithm.empty() ? std::nullopt : std::optional(part->algorithm)};
        for (const auto& n : part->notes) practised_part_.notes.push_back(*n);
    } else {
        const bool recorded = !song()->audio_path.empty();
        const auto path = recorded ? song()->audio_path : juce::String(juce::CharPointer_UTF8(backing.c_str())).trim().toStdString();
        if (path.empty() && expected_.empty()) return message = "This part has no notes to play", changed(kShell);
        if (path != sound_) {
            if (!path.empty()) return load_sound(path, true);  // plays once it is read
            if (project_->recording) project_->edit->deleteTrack(project_->recording.get()), project_->recording = nullptr;
            sound_.clear();
        }
        double len = project_->length();
        if (project_->recording)
            for (auto* c : project_->recording->getClips()) len = std::max(len, c->getPosition().getEnd().inSeconds() * project_->speed());
        if (const auto& m = doc->doc.global_analysis.time_signature; m && m->numerator >= 1 && m->numerator <= 16) bar = m->numerator;
        jam = {{"duration_sec", len}, {"loop_start_sec", r.from}, {"loop_end_sec", r.to}, {"loop", repeat && r.to > 0}, {"playback_rate", speed}, {"beats_per_bar", bar},
               {"metronome_enabled", click && click_bpm > 0}, {"count_in", count_in && click_bpm > 0}, {"bpm", click_bpm}, {"expected", guide},
               {"tag", {{"kind", "song"}, {"song_id", song_id}, {"track_id", track_id}, {"mode", own_pace ? "dtw_practice" : "jam_sync"}, {"min_confidence", hide}, {"transpose", shift(track_id)}}}};
        from = r.from, clicks = count_in ? click_bpm : 0;
        project_->loop(repeat && r.to > 0 ? r.from : 0, repeat && r.to > 0 ? r.to : 0);
    }
    if (!own_) arrange(true);
    project_->stop();
    project_->set_speed(speed);
    if (!own_) project_->set_shift(steps);
    project_->sound_from(clicks > 0 ? from : 0);
    project_->play(from - (clicks > 0 ? bar * 60 / clicks : 0));  // a bar early: the count-in, of clicks only
    engine_->ears().follow(project_.get());
    starting_ = std::move(jam);
    roll(++asked_, 1000);
}
// --- recording ----------------------------------------------------------------------------------

static bool armed(te::AudioTrack& t) { return bool(t.state[juce::Identifier("f0_arm")]); }
static bool keyed(te::AudioTrack& t) {
    for (auto* p : t.pluginList) if (p->isSynth()) return true;
    return false;
}

bool Model::any_armed() const {
    if (!own_ || !project_) return false;
    for (auto* t : project_->tracks()) if (armed(*t)) return true;
    return false;
}

void Model::record() {
    if (recorder_) return stop();
    if (!own_ || !project_ || playing) return;
    bool sound = false, keys = false, written = false;
    for (auto* t : project_->tracks())
        if (armed(*t)) {
            (keyed(*t) ? keys : sound) = true;
            if (keyed(*t) && t->getClips().isEmpty()) sound = written = true;  // an empty one is written from the microphone
        }
    if (!sound && !keys) return toast("Arm a track to record on first");
    auto& ears = engine_->ears();
    auto& tr = project_->edit->getTransport();
    auto& ts = project_->edit->tempoSequence;
    const double rate = ears.sample_rate();
    const auto loop_range = tr.getLoopRange();
    const bool looped = tr.looping.get() && !loop_range.isEmpty();
    const auto from = looped ? loop_range.getStart() : tr.getPosition();
    const auto start = count_in ? ts.toTime(ts.toBeats(from) - te::BeatDuration::fromBeats(ts.getTimeSigAt(from).numerator.get())) : from;
    // The round trip as measured in Setup; else what the sound card says of itself.
    std::int64_t trip = ears.reported_capture_latency() + ears.reported_playback_latency();
    if (now && now->calibration.state == "done") trip = std::llround(now->calibration.ms * rate / 1000);
    const auto dir = project_->folder() != juce::File() ? project_->folder().getChildFile("audio") : juce::File(Api::data().string()).getChildFile("recordings-desktop");
    const auto name = "Recording " + juce::Time::getCurrentTime().formatted("%Y-%m-%d %H-%M-%S");
    recorder_ = std::make_unique<Recorder>(Recorder::Setup{.wav = sound ? dir.getChildFile(name + ".wav") : juce::File(), .mid = keys ? dir.getChildFile(name + ".mid") : juce::File(),
                                                           .rate = rate, .round_trip = trip, .out_latency = ears.reported_playback_latency(), .from = from.inSeconds(),
                                                           .loop_from = looped ? from.inSeconds() : 0, .loop_to = looped ? loop_range.getEnd().inSeconds() : 0, .notes = written});
    if (recorder_->trouble().isNotEmpty()) return recorder_.reset(), toast("Could not write to " + dir.getFullPathName().toStdString());
    project_->edit->setClickTrackRange(te::TimeRange(start, from));  // the count-in clicks
    ears.tape(recorder_.get());
    project_->play(start.inSeconds() * project_->speed());
    ears.follow(project_.get());
    message.clear(), changed(kAll);
}

void Model::keep_recording(const std::string& why) {
    const auto r = std::move(recorder_);
    engine_->ears().tape(nullptr);
    te::MidiClip::Ptr notes;
    if (project_) project_->edit->setClickTrackRange({});
    if (project_ && std::exchange(fresh_recording_, false)) {
        notes = keep_recording_project(*project_, *r);
        if (project_->folder() != juce::File()) remember(project_->folder());
        else toast("The recording could not be saved: save the project to keep it");
    } else if (project_) r->keep(*project_);
    if (!why.empty()) toast(why);
    if (notes) juce::MessageManager::callAsync([this, notes, raw = project_.get(), alive = std::weak_ptr(alive_)] {
        if (!alive.expired() && project_.get() == raw && open_roll) open_roll(notes.get());
    });
    changed(kAll);
}

// Each armed audio track: off, on, or "auto" (while recording, and while stopped to set a level).
void Model::monitor() {
    bool on = false;
    if (own_ && project_)
        for (auto* t : project_->tracks())
            if (armed(*t) && !keyed(*t)) {
                const auto m = t->state[juce::Identifier("f0_monitor")].toString();
                on = on || m == "on" || (m == "auto" && (recorder_ || !playing));
            }
    engine_->ears().monitor(on);
}

// Stop goes back to the start marker; with "stay where you stopped" in Setup the marker moves there.
void Model::stop(std::optional<bool> stay) {
    if (recorder_) keep_recording({});
    ++asked_, preparing.clear(), starting_ = nullptr;
    if (const auto j = now ? now->jam_now() : std::nullopt; j && stay.value_or(prefs->getBoolValue("stopInPlace", false)) && j->elapsed >= 0 && !drill && loop.to <= 0) set_loop({j->song_time(), 0});
    engine_->send("stop_jam");
    if (project_) project_->stop();
}
void Model::jump(int dir) {
    if (!can_jump() || loop.to > 0) return;
    const auto j = now ? now->jam_now() : std::nullopt;
    const double t = ms() - jumped_at_ < 700 ? jumped_to_ : playing && j ? j->song_time() : loop.from;  // pressed again before it got there
    const double to = bar_from(t, dir, beats, bpm());
    if (dir > 0 && to >= length() - 0.5) return;
    jumped_to_ = to, jumped_at_ = ms();
    set_loop({to, 0});
    if (playing) play(Loop{to, 0});
}
void Model::set_speed(double v) {
    speed = v, changed(kTransport);
    juce::Timer::callAfterDelay(40, [this, alive = std::weak_ptr(alive_), n = ++speeding_] {  // a drag passes many values
        if (alive.expired() || n != speeding_ || !playing || !project_) return;
        // The jam goes over 70 ms ahead, as soon as it can, and its take ends there; Tracktion with it.
        auto& ears = engine_->ears();
        engine_->send("set_speed", {{"playback_rate", speed}});
        speed_at(ears.clock() + std::uint64_t(0.07 * ears.sample_rate()), n);
    });
}
void Model::speed_at(std::uint64_t sample, int n) {
    if (n != speeding_ || !project_) return;
    if (auto& ears = engine_->ears(); ears.clock() < sample)
        return juce::Timer::callAfterDelay(1, [this, alive = std::weak_ptr(alive_), sample, n] { if (!alive.expired()) speed_at(sample, n); });
    project_->set_speed(speed), engine_->ears().follow(project_.get());
}
void Model::set_fade(double v) {
    fade = v, prefs->setValue("fade", v);
    arrange(false);
}

// --- takes --------------------------------------------------------------------------------------

const json* Model::row() const {
    for (const auto& h : history) if (text(h, "session_id") == selected) return &h;
    return nullptr;
}
void Model::load_history() {
    if (!api_up || song_id.empty()) return;
    api_.get("/sessions?song_id=" + song_id, [this, alive = std::weak_ptr(alive_), id = song_id](const Api::Answer& a) {
        if (alive.expired() || id != song_id || !a.ok()) return;
        history.assign(a.body.begin(), a.body.end());
        use_marks(), changed(kDock | kMarks);
    });
}
void Model::load_progress() {
    if (!api_up || song_id.empty()) return;
    api_.get("/progress?song_id=" + song_id, [this, alive = std::weak_ptr(alive_), id = song_id](const Api::Answer& a) {
        if (alive.expired() || id != song_id || !a.ok()) return;
        progress = a.body, difficulty = number(a.body["difficulty"], "level", 2);
        changed(kDock);
    });
}
void Model::use_marks() {
    marks_.clear();
    const auto it = reports.find(selected);
    if (const auto* r = row(); r && part && it != reports.end() && text(*r, "reference_track_id") == part->id) marks_ = marks_of(it->second);
}
void Model::select_take(const std::string& id) {
    selected = id, use_marks(), changed(kDock | kMarks);
    if (id.empty()) return;
    if (!reports.contains(id))
        api_.get("/sessions/" + id + "/report", [this, alive = std::weak_ptr(alive_), id](const Api::Answer& a) {
            if (!alive.expired() && a.ok()) reports[id] = a.body["report"], use_marks(), changed(kDock | kMarks);
        });
    if (const auto* r = row(); r && !text(*r, "lesson_id").empty() && !lessons.contains(id))
        api_.get("/lessons/" + text(*r, "lesson_id"), [this, alive = std::weak_ptr(alive_), id](const Api::Answer& a) { if (!alive.expired() && a.ok()) keep_lesson(id, a.body); });
}

// The engine keeps a take until it hears take_saved, so one that can't be stored now is tried again.
void Model::keep_take(const json& take) {
    const auto id = text(take, "take_id");
    if (!seen_.insert(id).second) return;
    const auto& tag = take["tag"];
    const auto& jam = take["jam"];
    const auto saved = [&] { engine_->send("take_saved", {{"take_id", id}}); };
    if (!tag.is_object() || number(take, "passes") == 0) return saved();  // stopped in the count-in
    const bool of_drill = text(tag, "kind") == "drill";
    const double from = number(jam, "loop_start_sec"), began = number(jam, "start_sec", from), end = number(jam, "end_sec"), rate = number(jam, "playback_rate", 1);
    // Stopped, moved or put to another speed at once: that was not a take.
    if (((!of_drill && !jam["loop"].get<bool>()) || text(take, "reason") == "speed" || began > from) && end - began < 2 * rate) return saved();
    dock = takes, dock_after_ = true;
    if (!playing) dock_open = true;
    const auto& inst = take["instrument"];
    const auto played_on = text(inst, "kind");
    const bool midi = profile(played_on).midi, chords = played_on == "chords";
    const auto& got = take["takes"];
    const char* which = midi ? "midi" : "audio";
    const auto label = of_drill ? "Drill: " + text(tag, "title") : "New take";
    changed(kAll);
    if (!got.contains(which)) {
        waiting.insert(waiting.begin(), {id, label, "unheard",
            midi ? "No MIDI notes came in. Is the keyboard connected? To play through the microphone, choose Piano or keyboard (microphone) at the top."
            : chords ? "No chords were heard. Check the mic level." : "No notes were heard. Check the mic level and that the right instrument is chosen."});
        return saved();
    }
    json body = {{"take_id", id}, {"song_id", tag["song_id"]}, {"reference_track_id", tag["track_id"]},
                 {"mode", of_drill || chords ? "jam_sync" : text(tag, "mode").empty() ? "jam_sync" : text(tag, "mode")}, {"instrument", chords ? "chords" : which}, {"user_take", got[which]},
                 {"loop_start_sec", from}, {"loop_end_sec", jam["loop_end_sec"]}, {"min_confidence", of_drill ? 0 : number(tag, "min_confidence")},
                 {"start_sec", began}, {"end_sec", end}, {"playback_rate", rate}, {"transpose", tag.value("transpose", 0)},
                 {"telemetry", {{"compensation_ms", take["compensation_ms"]}, {"calibrated", take["calibrated"]}, {"passes", take["passes"]}, {"reason", take["reason"]}, {"instrument", inst}}}};
    if (text(tag, "kind") == "project") return saved(), score_here(id, body);
    waiting.insert(waiting.begin(), {id, label, "scoring", "Scoring…"});
    store_take(id, std::move(body), text(tag, "song_id"));
}
void Model::score_here(const std::string& id, const json& body) {
    if (!own_ || !project_ || practised_part_.track_id != text(body, "reference_track_id")) return;  // the project went
    json a;
    try { a = score_take(practised_part_, body, id); } catch (const std::exception& x) {
        return waiting.insert(waiting.begin(), {id, "New take", "failed", std::string("Scoring failed: ") + x.what()}), changed(kDock);
    }
    if (project_->folder() == juce::File()) save_project();
    const auto now_t = std::time(nullptr);
    const std::tm utc = os::utc(now_t);
    char at[32];
    std::strftime(at, sizeof at, "%Y-%m-%dT%H:%M:%S+00:00", &utc);  // as the server writes it
    const json& s = a["summary"];
    json row = {{"session_id", id}, {"song_id", ""}, {"reference_track_id", body["reference_track_id"]}, {"mode", body["mode"]}, {"instrument", body["instrument"]},
                {"playback_rate", body["playback_rate"]}, {"composite_score", s["composite_score"]}, {"note_accuracy", s["note_accuracy"]},
                {"created_at", std::string(at)}, {"title", nullptr}, {"report", a["report"]}};
    if (!desk::keep_take(project_->folder(), row)) toast("The take could not be kept in the project's folder");
    reports[id] = a["report"], row.erase("report");
    history.insert(history.begin(), std::move(row));
    selected = id, use_marks(), changed(kDock | kMarks);
}
void Model::load_takes() {
    history.clear();
    if (own_ && project_)
        for (auto& r : takes_of(project_->folder())) {
            const auto id = text(r, "session_id");
            reports[id] = r["report"], r.erase("report"), history.push_back(std::move(r));
        }
    changed(kDock);
}
void Model::practise_track(const te::AudioTrack* t) {
    if (playing) stop();
    practised = t ? t->itemID.toString().toStdString() : "", track_id = practised;
    if (!t) part = nullptr, expected_.clear(), marks_.clear(), changed(kAll);
    else use_part();
}
void Model::store_take(const std::string& id, json body, const std::string& of) {
    api_.ask("POST", "/sessions", body, [this, alive = std::weak_ptr(alive_), id, body, of](const Api::Answer& a) {
        if (alive.expired()) return;
        const auto it = std::find_if(waiting.begin(), waiting.end(), [&](const Waiting& w) { return w.id == id; });
        if (a.ok()) {
            engine_->send("take_saved", {{"take_id", id}});
            if (it != waiting.end()) waiting.erase(it);
            const auto session = text(a.body, "session_id");
            reports[session] = a.body["report"];
            if (of == song_id) selected = session, load_history(), load_progress();
            return changed(kDock);
        }
        const bool never = a.status >= 400 && a.status < 500;  // it won't ever be accepted: the engine puts it aside
        if (it != waiting.end()) {
            it->state = never ? "failed" : "scoring";
            it->detail = never ? "Scoring failed: " + a.error : a.status == 503 ? a.error + " The take is kept and will be scored when the server can be used."
                         : a.status ? "The library reported an error. The take is kept; trying again…" : "The library is not running. The take is kept and will be scored when it is back.";
        }
        changed(kDock);
        if (never) return engine_->send("take_saved", {{"take_id", id}, {"refused", true}});
        juce::Timer::callAfterDelay(4000, [this, alive, id, body, of] { if (!alive.expired()) store_take(id, body, of); });
    });
}

std::string Model::plain_label(const json& r) const {
    if (const auto t = text(r, "reference_track_id"); is_drill(t)) {
        const auto it = drill_titles_.find(t);
        return "Drill: " + (it == drill_titles_.end() ? "practice" : it->second);
    }
    int n = 0;
    for (auto h = history.rbegin(); h != history.rend(); ++h) {  // in the order they were played
        if (!is_drill(text(*h, "reference_track_id"))) ++n;
        if (text(*h, "session_id") == text(r, "session_id")) break;
    }
    return "Take " + std::to_string(n);
}
std::string Model::label_of(const json& r) const { const auto t = text(r, "title"); return t.empty() ? plain_label(r) : t; }
std::string Model::how_of(const json& r) const {
    auto s = when(text(r, "created_at"));
    const auto played_on = text(r, "instrument");
    for (const auto& p : kProfiles) if (played_on == p.kind) { const std::string l = p.label; s += ", " + l.substr(0, l.find(" (")); }
    if (const double v = number(r, "playback_rate", 1); v != 1) s += ", " + std::to_string(std::lround(v * 100)) + "% speed";
    return s;
}
void Model::keep_lesson(const std::string& session, json l) {
    for (auto& d : l["drills"]) {
        if (!d.contains("notation")) d["notation"] = text(d, "tabs");  // a lesson from before P6
        drill_titles_[text(d["track"], "track_id")] = text(d, "title");
    }
    lessons[session] = std::move(l), changed(kDock);
}
void Model::fetch_helper(bool models) {
    helper::offer(models, [this, alive = std::weak_ptr(alive_)](bool ok) {
        if (alive.expired()) return;
        if (ok) api_.stop();  // one started before the models were there starts again, with them
        api_.launch();
        if (ok) toast("Ready. The library is starting; import again in a moment.");
    });
}
void Model::remove_helper() {
    if (Api::helped()) api_.stop();
    helper::remove();
    toast("The analysis part was removed.");
}
void Model::write_lesson() {
    if (!elsewhere_ && ((!api_up && !Api::can_start()) || (Api::helped() && !helper::ready(helper::Part::models)))) return fetch_helper(true);
    const auto id = selected;
    lessons[id] = "writing", changed(kDock);
    api_.ask("POST", "/tutor/lesson", {{"session_id", id}, {"instrument", kind}, {"key", key}, {"layout", layout}, {"difficulty_level", int(difficulty)}}, [this, alive = std::weak_ptr(alive_), id](const Api::Answer& a) {
        if (alive.expired()) return;
        if (!a.ok()) return lessons[id] = "Drills failed: " + a.error, changed(kDock);
        keep_lesson(id, a.body), load_history();
    });
}
void Model::practise(const std::optional<json>& d) { drill = d, use_part(); }

// --- commands, for the palette ------------------------------------------------------------------

// --- projects ---

static juce::File data_dir() { return juce::File(Api::data().string()); }

bool Model::unsaved() const {
    if (!own_ || !project_) return false;
    const auto f = project_->folder();
    return project_->edit->hasChangedSinceSaved() || (f != juce::File() && Project::newer_autosave(f));
}
std::string Model::project_title() const {
    return project_ && own_ && project_->folder() != juce::File() ? project_->folder().getFileName().toStdString() : "Untitled";
}
std::vector<juce::File> Model::recent() const {
    std::vector<juce::File> r;
    for (const auto& p : juce::StringArray::fromTokens(prefs->getValue("recentProjects"), "\n", ""))
        if (p.isNotEmpty() && juce::File(p).isDirectory()) r.emplace_back(p);
    return r;
}
void Model::remember(const juce::File& folder) {
    juce::StringArray all;
    all.add(folder.getFullPathName());
    for (const auto& f : recent()) if (f != folder && all.size() < 12) all.add(f.getFullPathName());
    prefs->setValue("recentProjects", all.joinIntoString("\n"));
}
void Model::leave(std::function<void()> go) {
    if (!unsaved() || !ask_unsaved) return go();
    ask_unsaved([this, go = std::move(go), alive = std::weak_ptr(alive_)](int choice) {
        if (alive.expired() || choice == 0 || (choice == 1 && !save_project())) return;
        go();
    });
}
void Model::own_project(std::unique_ptr<Project> p) {
    if (playing) stop();
    const auto title = !p && doc ? doc->entry.title : std::string();
    if (p) {
        if (project_) project_->stop();
        engine_->ears().follow(nullptr);
        project_ = std::move(p), made_from_ = &own_, sound_.clear();
    }
    starting_ = nullptr, own_ = true, to_project_.clear(), message.clear(), practised.clear();
    turn_to("");
    apply_keys();
    if (!title.empty() && project_) {  // from a song: kept at once, under its title
        auto f = Project::folder_for(data_dir(), juce::String::fromUTF8(title.c_str()));
        for (int n = 2; f.exists(); ++n) f = Project::folder_for(data_dir(), juce::String::fromUTF8(title.c_str()) + " " + juce::String(n));
        if (project_->save_to(f)) remember(f);
    }
    load_takes();
    changed(kAll);
}
void Model::close_project() {
    if (playing) stop();
    own_ = false, made_from_ = nullptr, practised.clear(), history.clear(), selected.clear();
    if (project_) project_->stop();
    engine_->ears().follow(nullptr);
    project_.reset(), make_project();
}
void Model::new_project() {
    leave([this] {
        if (!waves_) return;
        auto p = Project::empty(*te_);
        const auto* raw = p.get();
        p->edit->resetChangedStatus();
        own_project(std::move(p));
        // Tracktion marks a new edit as changed a moment after it is made: that is not the user's work.
        juce::Timer::callAfterDelay(250, [this, raw, alive = std::weak_ptr(alive_)] {
            if (!alive.expired() && project_.get() == raw && project_->folder() == juce::File() && !project_->edit->getUndoManager().canUndo()) project_->edit->resetChangedStatus();
        });
    });
}
void Model::new_recording() {
    leave([this] {
        if (!waves_ || playing) return;
        auto p = recording_project(*te_, click_bpm > 0 ? click_bpm : 120, data_dir());
        if (p->folder() != juce::File()) remember(p->folder());
        own_project(std::move(p));
        if (!project_ || !own_) return;
        record();
        fresh_recording_ = recording();
        changed(kAll);
    });
}
void Model::open_project(const juce::File& folder) {
    leave([this, folder] {
        if (!waves_) return;
        auto p = Project::open(*te_, folder, Project::newer_autosave(folder));
        if (!p) return toast("This folder has no project to open");
        remember(folder);
        own_project(std::move(p));
    });
}
bool Model::save_project() {
    if (!own_ || !project_) return false;
    auto f = project_->folder();
    for (int n = 1; f == juce::File() || (n > 1 && f.exists()); ++n) f = Project::folder_for(data_dir(), n == 1 ? "Untitled" : "Untitled " + juce::String(n));
    if (!project_->save_to(f)) return toast("The project could not be saved"), false;
    remember(f), changed(kSongs | kShell);
    return true;
}
bool Model::save_project_as(const std::string& name) {
    if (!own_ || !project_) return false;
    const auto f = Project::folder_for(data_dir(), juce::String::fromUTF8(name.c_str()));
    if (f != project_->folder() && f.exists()) return toast("A project with this name is there already"), false;
    if (!project_->save_to(f)) return toast("The project could not be saved"), false;
    remember(f), changed(kSongs | kShell);
    return true;
}
void Model::rename_project(const juce::File& folder, const std::string& name) {
    const auto to = folder.getSiblingFile(Project::folder_for(data_dir(), juce::String::fromUTF8(name.c_str())).getFileName());
    if (to == folder) return;
    if (to.exists()) return toast("A project with this name is there already");
    if (own_ && project_ && project_->folder() == folder) {  // open: written anew, then the old one goes
        if (!project_->save_to(to)) return toast("The project could not be renamed");
        folder.moveToTrash();
    } else if (!folder.moveFileTo(to)) return toast("The project could not be renamed");
    juce::StringArray all;
    for (const auto& f : recent()) all.add((f == folder ? to : f).getFullPathName());
    prefs->setValue("recentProjects", all.joinIntoString("\n"));
    changed(kSongs | kShell);
}
void Model::remove_project(const juce::File& folder) {
    if (own_ && project_ && project_->folder() == folder) close_project();
    if (!folder.moveToTrash()) toast("The project could not be moved to the bin");
    juce::StringArray all;
    for (const auto& f : recent()) if (f != folder) all.add(f.getFullPathName());
    prefs->setValue("recentProjects", all.joinIntoString("\n"));
    changed(kAll);
}
void Model::project_from_song(const std::string& id) {
    leave([this, id] {
        if (own_) close_project();
        if (doc && doc->entry.id == id && project_ && !drill) return own_project(nullptr);
        to_project_ = id, open_song(id);
    });
}

std::vector<Command> Model::commands() {
    const bool has = song() && !parts().empty();
    const bool still = !can_jump() || loop.to > 0;
    std::vector<Command> c = {
        {"Pause", "", [this] { stop(true); }, !playing || drill || loop.to > 0},
        {"Back a bar", "", [this] { jump(-1); }, still},
        {"Forward a bar", "", [this] { jump(1); }, still},
        {click ? "Click off" : "Click on", "", [this] { click = !click, changed(kTransport); }, playing || click_bpm <= 0 || drill},
        {count_in ? "Count-in off" : "Count-in on", "", [this] { count_in = !count_in, prefs->setValue("countIn", count_in), changed(kTransport); }, playing || click_bpm <= 0 || drill},
        {"Clear the loop", "", [this] { set_loop({}); }, playing || (loop.from <= 0 && loop.to <= 0)},
        {"Save the project as…", "", [this] { if (ask_name) ask_name("Save the project as", project_title(), [this](std::string n) { save_project_as(n); }); }, !own_},
        {"Import a song…", "", [this] { choose_file(); }, playing},
        {"Add the demo song", "", [this] { import_demo(); }, playing},
        {"Fit to my instrument", "", [this] { dock = fit, dock_open = true, changed(kDock); }, own_ || !doc},
        {"Export all parts as MIDI", "", [this] { export_midi("All parts"); }, !has},
        {"Export the loop as MIDI, all parts", "", [this] { export_midi("The loop", "", loop.from, loop.to); }, !has || loop.to <= 0},
        {"Export this part as MIDI", "", [this] { export_midi("This part", track_id); }, !has || track_id.empty()},
        {browser_open ? "Hide the song list" : "Show the song list", "", [this] { browser_open = !browser_open, changed(kAll); }},
        {dock_open ? "Hide takes, coach and progress" : "Show takes, coach and progress", "", [this] { dock_open = !dock_open, changed(kAll); }},
    };
    for (const auto& f : recent()) c.push_back({"Open project " + f.getFileName().toStdString(), "", [this, f] { open_project(f); }, playing});
    for (const auto& s : songs) if (s.id != song_id) c.push_back({"Open " + s.title, "", [this, id = s.id] { open_song(id); }, playing});
    for (const auto* t : parts()) if (t->track_id != track_id) c.push_back({"Show part: " + part_name(*t), "", [this, id = t->track_id] { show_part(id); }, playing || drill});
    return c;
}

}  // namespace f0craft::desk
