// The desktop application: the web Studio's window, with the engine in the same program.
//
//   f0craft-desktop [--song ID] [--view live|studio|setup]
//   Options for tests: --library FILE, --silent (a pretend sound card), --check PICTURE.png (says how the
//   drawing did, leaves a picture and quits), --play SECONDS, --edit, --project (one made from the song), --tracks N (that many, its tracks copied), --dock takes|coach|progress, --size WxH
#include "live_view.hpp"
#include "studio_view.hpp"

#include <juce_audio_utils/juce_audio_utils.h>

#include <algorithm>
#include <cstdio>

using namespace f0craft::desk;

namespace {

using J = juce::Justification;
enum View { live, studio, setup };
constexpr const char* kViews[] = {"Live", "Studio", "Setup"};

struct Args : juce::StringArray {
    bool has(const char* name) const { return contains(name); }
    juce::String after(const char* name) const { const int i = indexOf(name); return i < 0 ? juce::String() : (*this)[i + 1]; }
};

// Something over the whole window: a click beside it or Escape closes it.
struct Over : juce::Component {
    juce::Rectangle<int> box;
    std::function<void()> on_close;
    void close() { juce::MessageManager::callAsync([f = on_close] { if (f) f(); }); }
    void mouseDown(const juce::MouseEvent& e) override { if (!box.contains(e.getPosition())) close(); }
    bool keyPressed(const juce::KeyPress& k) override { if (k == juce::KeyPress::escapeKey) close(); return true; }  // nothing behind it hears a key
    void paint(juce::Graphics& g) override {
        g.fillAll(juce::Colours::black.withAlpha(.5f));
        g.setColour(colour(Token::raised)), g.fillRoundedRectangle(box.toFloat(), 6), g.setColour(colour(Token::border_strong)), g.drawRoundedRectangle(box.toFloat().reduced(.5f), 6, 1);
    }
};

// Every command, by name.
struct Palette : Over, juce::KeyListener {
    explicit Palette(std::vector<Command> c) : all(std::move(c)) {
        std::erase_if(all, [](const Command& x) { return x.off || x.label.empty(); });
        setTitle("Commands"), field.setTitle("Command"), field.setFont(font(1.17f)), field.setIndents(12, 4), field.setJustification(J::centredLeft);
        field.setTextToShowWhenEmpty("Type a command or a song", colour(Token::muted)), field.addKeyListener(this), field.onTextChange = [this] { at = first = 0, filter(); };
        field.getProperties().set("bare", true), field.setColour(juce::TextEditor::backgroundColourId, colour(Token::raised)), addAndMakeVisible(field), filter();
    }
    std::vector<Command> all, shown;
    juce::TextEditor field;
    int at = 0, first = 0;  // first: the top row in view
    static constexpr int kRow = 29;
    int rows() const { return std::max(1, (getHeight() / 2) / kRow); }
    void filter() {
        const auto words = juce::StringArray::fromTokens(field.getText().toLowerCase(), true);
        shown.clear();
        for (const auto& c : all) { const auto l = u8(c.label).toLowerCase(); if (shown.size() < 40 && std::all_of(words.begin(), words.end(), [&](const auto& w) { return l.contains(w); })) shown.push_back(c); }
        resized(), repaint();
    }
    void resized() override {
        const int w = std::min(560, getWidth() * 9 / 10), n = std::clamp(int(shown.size()), 1, rows());
        box = {(getWidth() - w) / 2, getHeight() * 12 / 100, w, 41 + n * kRow + 8}, field.setBounds(box.withHeight(40).reduced(2, 1));
    }
    void run(int i) { if (i < 0 || i >= int(shown.size())) return; juce::MessageManager::callAsync([f = on_close, r = shown[std::size_t(i)].run] { f(), r(); }); }
    void move(int by) { at = std::clamp(at + by, 0, std::max(0, int(shown.size()) - 1)), first = std::clamp(first, std::max(0, at - rows() + 1), at), repaint(); }
    bool keyPressed(const juce::KeyPress& k, juce::Component*) override {
        if (k == juce::KeyPress::downKey) return move(1), true;
        if (k == juce::KeyPress::upKey) return move(-1), true;
        if (k == juce::KeyPress::returnKey) return run(at), true;
        if (k == juce::KeyPress::escapeKey) return close(), true;
        return false;
    }
    int row_at(juce::Point<int> p) const { const int y = p.y - box.getY() - 45; return box.contains(p) && y >= 0 && y / kRow < rows() ? y / kRow + first : -1; }
    void mouseMove(const juce::MouseEvent& e) override { if (const int i = row_at(e.getPosition()); i >= 0 && i < int(shown.size()) && i != at) at = i, repaint(); }
    void mouseUp(const juce::MouseEvent& e) override { run(row_at(e.getPosition())); }
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& w) override { first = std::clamp(first + (w.deltaY > 0 ? -2 : 2), 0, std::max(0, int(shown.size()) - rows())), repaint(); }
    void paint(juce::Graphics& g) override {
        Over::paint(g);
        g.setColour(colour(Token::border)), g.fillRect(box.getX(), box.getY() + 40, box.getWidth(), 1);
        auto r = box.withTrimmedTop(45).reduced(4, 0);
        if (shown.empty()) g.setColour(colour(Token::muted)), g.setFont(font()), g.drawText("Nothing matches.", r.removeFromTop(kRow).reduced(10, 0), J::centredLeft, false);
        for (int i = first; i < std::min(int(shown.size()), first + rows()); ++i) {
            const auto& c = shown[std::size_t(i)];
            const auto line = r.removeFromTop(kRow);
            if (i == at) g.setColour(colour(Token::select_soft)), g.fillRoundedRectangle(line.toFloat(), 4), g.setColour(colour(Token::select)), g.fillRect(line.withWidth(2));
            g.setFont(font()), g.setColour(colour(Token::text)), g.drawText(u8(c.label), line.reduced(10, 0), J::centredLeft, true);
            if (!c.keys.empty()) g.setColour(colour(Token::muted)), g.drawText(u8(c.keys), line.reduced(10, 0), J::centredRight, false);
        }
    }
};

// Rename or remove a song or a take. Removing asks once more, in the same place.
struct EditDialog : Over {
    EditDialog(Model& x, StudioView::Editing e) : m(x), item(std::move(e)) { setTitle(u8("Rename or remove " + (item.name.empty() ? item.placeholder : item.name))), addAndMakeVisible(column), make(); }
    Model& m;
    StudioView::Editing item;
    Column column{14};
    Field* field = nullptr;
    bool sure = false, busy = false;
    std::string error;
    void make() {
        const auto typed = field ? field->value() : item.name;
        column.refill([&] {
            field = nullptr;
            column.make<Text>(item.name.empty() ? item.placeholder : item.name, Token::text, 1.17f, true);
            if (sure) column.make<Text>(std::string(item.song ? "The song, its recording, and its takes and drills are removed." : "The take, its score and the drills written from it are removed.") + " This can't be undone.");
            else {
                column.make<Text>("Name", Token::muted);
                field = &column.make<Field>("Name", typed, std::function<void(const std::string&)>{}, item.placeholder);
                field->setInputRestrictions(200), field->onReturnKey = [this] { save(); }, field->onEscapeKey = [this] { close(); };
            }
            if (!error.empty()) column.make<Text>(error, Token::error);
            auto& r = column.make<Row>(12, false);
            if (sure) {  // "Keep it" is where "Remove…" was: a double click removes nothing
                r.make<Button>("Keep it", [this] { sure = false, make(); }).enabled(!busy), r.make<Space>();
                r.make<Button>(item.song ? "Remove the song" : "Remove the take", [this] { run([this](Api::Done d) { m.remove(item.song, item.id, d); }); }, Button::danger).enabled(!busy);
            } else {
                r.make<Button>("Remove…", [this] { sure = true, make(); }, Button::danger).enabled(!busy), r.make<Space>();
                r.make<Button>("Cancel", [this] { close(); }), r.make<Button>("Save", [this] { save(); }, Button::primary_small).enabled(!busy);
            }
        });
        resized(), repaint();
    }
    void save() {
        const auto name = u8(field->value()).trim().toStdString();
        if (!busy && !(item.song && name.empty())) run([this, name](Api::Done d) { m.rename(item.song, item.id, name, d); });
    }
    void run(const std::function<void(Api::Done)>& f) {
        busy = true, error.clear(), make();
        f([self = SafePointer<EditDialog>(this)](const Api::Answer& a) {
            if (!self) return;
            if (a.ok()) return self->close();
            self->busy = false, self->error = a.error, self->make();
        });
    }
    void resized() override {
        const int w = std::min(440, getWidth() * 9 / 10), h = column.height_for(w - 36) + 36;
        box = juce::Rectangle<int>(w, h).withCentre(getLocalBounds().getCentre()), column.setBounds(box.reduced(18));
    }
    void visibilityChanged() override { if (field && isShowing()) field->grabKeyboardFocus(); }
};

// Short notes that something finished, which go by themselves.
struct Toasts : juce::Component {
    Toasts() { setInterceptsMouseClicks(false, false); }
    std::vector<std::pair<std::string, double>> list;
    void add(const std::string& s) { list.emplace_back(s, juce::Time::getMillisecondCounterHiRes() + 4000); if (list.size() > 3) list.erase(list.begin()); repaint(); }
    void frame() { if (std::erase_if(list, [](const auto& t) { return t.second < juce::Time::getMillisecondCounterHiRes(); })) repaint(); }
    void paint(juce::Graphics& g) override {
        int bottom = getHeight() - 16;
        for (auto t = list.rbegin(); t != list.rend(); ++t) {
            juce::AttributedString s;
            s.append(u8(t->first), font(), colour(Token::text));
            juce::TextLayout l;
            l.createLayout(s, std::min(460.0f, float(getWidth()) - 60));
            const auto r = juce::Rectangle<float>(l.getWidth() + 30, l.getHeight() + 18).withBottomY(float(bottom)).withRightX(float(getWidth()) - 16);
            g.setColour(colour(Token::raised)), g.fillRoundedRectangle(r, 4), g.setColour(colour(Token::border_strong)), g.drawRoundedRectangle(r.reduced(.5f), 4, 1);
            l.draw(g, r.reduced(15, 9)), bottom = int(r.getY()) - 8;
        }
    }
};

struct Main : juce::Component, juce::KeyListener {
    static Model::Options options(const Args& a) {
        return {.silent = a.has("--silent"), .library = a.after("--library").toStdString(), .song = a.after("--song").toStdString()};
    }
    explicit Main(const Args& args) : m(options(args)), live_view(m), studio_view(m), setup_view(m) {
        set_high_contrast(m.prefs->getBoolValue("highContrast")), look.recolour();
        actions.load(m.prefs->getValue("keys")), actions.store = [this](const juce::String& s) { m.prefs->setValue("keys", s), make_topbar(), m.changed(Model::kAll); };
        actions.name = [this](juce::CommandID id) { return name_of(id); };
        actions.possible = [this](juce::CommandID id) { return possible(id); };
        actions.run = [this](juce::CommandID id) { run(id); };
        juce::Desktop::getInstance().setGlobalScaleFactor(float(m.prefs->getDoubleValue("scale", 1)));
        for (auto* c : std::initializer_list<juce::Component*>{&topbar, &live_view, &studio_view, &setup_view, &toasts}) addAndMakeVisible(c);
        setWantsKeyboardFocus(true), setOpaque(true), pointed();  // watches the mouse from here on
        m.on_change = [this](int what) { make_topbar(), studio_view.changed(what), live_view.changed(what); if (what & Model::kShell) setup_view.frame(); };
        m.on_toast = [this](const std::string& s) { toasts.add(s); };
        m.choose_file = [this] { choose(); };
        m.choose_project = [this] {
            chooser = std::make_unique<juce::FileChooser>("Open a project", juce::File(Api::data().string()).getChildFile("projects"));
            chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories, [this](const juce::FileChooser& c) { if (const auto f = c.getResult(); f.isDirectory()) m.open_project(f); });
        };
        m.ask_unsaved = [](std::function<void(int)> then) {
            juce::AlertWindow::showAsync(juce::MessageBoxOptions().withIconType(juce::MessageBoxIconType::QuestionIcon).withTitle("Unsaved project")
                .withMessage("This project has changes that are not saved.").withButton("Save", 1).withButton("Don't save", 2).withButton("Cancel", 0),
                [then](int r) { then(r); });
        };
        m.ask_name = [](const std::string& title, const std::string& initial, std::function<void(std::string)> then) {
            auto* w = new juce::AlertWindow(u8(title), "Name", juce::MessageBoxIconType::NoIcon);
            w->addTextEditor("name", u8(initial)), w->addButton("Save", 1, juce::KeyPress(juce::KeyPress::returnKey)), w->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
            w->enterModalState(true, juce::ModalCallbackFunction::create([w, then](int r) {
                if (r == 1) if (const auto n = w->getTextEditorContents("name").trim(); n.isNotEmpty()) then(n.toStdString());
            }), true);
        };
        studio_view.on_edit = [this](StudioView::Editing e) { open(std::make_unique<EditDialog>(m, std::move(e))); };
        setup_view.on_start = [this](bool recording) { show(studio), recording ? m.new_recording() : void(); };
        setup_view.on_theme = [this] { look.recolour(), sendLookAndFeelChange(), m.changed(Model::kAll), setup_view.refill(), repaint(); };

        if (args.has("--check")) checking = true, check = juce::File::getCurrentWorkingDirectory().getChildFile(args.after("--check"));
        play_for = args.after("--play").getDoubleValue(), tracks_for = args.after("--tracks").getIntValue();
        if (args.has("--edit")) m.edit = true;
        if (!checking && !args.has("--silent")) update_check();
        if (args.has("--project")) m.project_from_song(args.after("--song").toStdString());
        if (const auto d = args.after("--dock"); d.isNotEmpty()) m.dock = d == "coach" ? Model::coach : d == "progress" ? Model::progress_tab : d == "mixer" ? Model::mixer : d == "fit" ? Model::fit : Model::takes;
        auto v = args.after("--view");
        if (v.isEmpty()) v = m.first_start() ? "setup" : m.prefs->getValue("view", "studio");
        show(v == "live" ? live : v == "setup" ? setup : studio);
        const auto size = juce::StringArray::fromTokens(args.after("--size"), "x", "");
        size.size() == 2 ? setSize(size[0].getIntValue(), size[1].getIntValue()) : setSize(1440, 900);
    }
    ~Main() override { m.on_change = nullptr, m.on_toast = nullptr, over = nullptr; }

    void show(View v) {
        view = v, m.prefs->setValue("view", juce::String(kViews[v]).toLowerCase());
        live_view.setVisible(v == live), studio_view.setVisible(v == studio), setup_view.setVisible(v == setup);
        make_topbar();
    }

    // --- the bar at the top ---
    struct Status { std::string text; bool good = false, warn = false; };
    Status status() const {
        const bool audio = !profile(m.kind).midi;
        if (!m.now) return {m.trouble(), false, false};
        const auto& t = *m.now;
        if (audio && !t.mic) return {"No microphone connected. Check that your audio interface is plugged in.", false, true};
        if (!t.outputs) return {"No audio output connected. Check that your audio interface is plugged in.", false, true};
        return {audio ? "Listening on " + port_label(t.mic_port) : "Playing to " + port_label(t.output_port), true, false};
    }
    std::string latency() const {
        if (!m.now) return "Latency";
        const auto& c = m.now->calibration;
        return c.state == "done" ? "Latency " + std::to_string(std::lround(c.ms)) + " ms" : "Not calibrated";
    }
    void make_topbar() {
        const auto s = status();
        const auto l = latency();
        topbar_shown = s.text + l;
        topbar.refill([&] {
            topbar.make<Text>("F0Craft", Token::text, 1.33f, true);
            auto tabs = std::make_unique<Tabs>();
            for (int i = 0; i < 3; ++i) { auto& b = tabs->make<ViewTab>(kViews[i], [this, i] { show(View(i)); }); b.lit(view == i).tip(std::string(kViews[i]) + " (Alt+" + std::to_string(i + 1) + ")"); }
            topbar.add(std::move(tabs));
            auto inst = std::make_unique<Select>("Instrument");
            std::vector<std::pair<std::string, std::string>> o;
            for (const auto& p : kProfiles) o.emplace_back(p.kind, p.label);
            inst->options(o, m.kind), inst->setEnabled(!m.playing), inst->on_choose = [this](const std::string& k) { m.set_instrument(k, m.key); };
            topbar.add(labelled("Instrument", std::move(inst)));
            if (m.kind == "harmonica") {
                auto k = std::make_unique<Select>("Key");
                o.clear();
                for (const char* x : kHarpKeys) o.emplace_back(x, x);
                k->options(o, m.key), k->setEnabled(!m.playing), k->on_choose = [this](const std::string& x) { m.set_instrument(m.kind, x); };
                topbar.add(labelled("Key", std::move(k)));
            }
            topbar.make<Space>();
            auto& c = topbar.make<Button>("Commands", [this] { palette(); }, Button::chip);
            c.keys = keys_of(cmd::palette), c.tip(with_keys("Every command, by name", cmd::palette));
            auto& lat = topbar.make<Button>(l, [this] { show(setup); }, Button::chip);
            lat.ink = m.now && m.now->calibration.state == "done" ? Token::text : Token::error, lat.id = "latency", lat.tip("Round-trip latency: timing scores are corrected by it");
            auto& st = topbar.make<Button>(s.text, [this] { show(setup); }, Button::chip);
            st.ink = s.warn ? Token::error : Token::text, st.on = s.good, st.id = "status";
        });
        topbar.resized();
    }
    struct Tabs : Row {
        Tabs() : Row(2, false) {}
        int wanted_width() override { return Row::wanted_width() + 6; }
        int height_for(int) override { return 30; }
        void resized() override { int x = 3; for (auto& p : pieces) { const int w = p->wanted_width(); p->it().setBounds(x, 3, w, 24), x += w + 2; } }
        void paint(juce::Graphics& g) override { g.setColour(colour(Token::app)), g.fillRoundedRectangle(getLocalBounds().toFloat(), 6); }
    };
    struct ViewTab : Button {
        ViewTab(const std::string& s, std::function<void()> f) : Button(s, std::move(f), tab) {}
        void paintButton(juce::Graphics& g, bool over, bool down) override {
            if (on) g.setColour(colour(Token::raised)), g.fillRoundedRectangle(getLocalBounds().toFloat(), 4);
            Button::paintButton(g, over, down);
        }
    };

    // Once a day at most, asks GitHub for the latest version. Nothing is sent but the request itself.
    void update_check() {
        if (!m.prefs->getBoolValue("updateCheck", true)) return;
        const auto now = juce::Time::currentTimeMillis();
        if (now - m.prefs->getValue("updateChecked", "0").getLargeIntValue() < 24 * 3600 * 1000) return;
        m.prefs->setValue("updateChecked", juce::String(now));
        juce::Thread::launch([self = SafePointer<Main>(this)] {
            const auto in = juce::URL("https://api.github.com/repos/d093w1z/f0craft/releases/latest")
                                .createInputStream(juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress).withExtraHeaders("User-Agent: F0Craft").withConnectionTimeoutMs(10'000));
            if (!in) return;
            const auto tag = juce::JSON::parse(in->readEntireStreamAsString())["tag_name"].toString();
            if (!newer_version(F0CRAFT_VERSION, tag.toStdString())) return;
            juce::MessageManager::callAsync([self, tag] {
                if (self) self->m.toast("Version " + tag.trimCharactersAtStart("v").toStdString() + " is out: github.com/d093w1z/f0craft/releases/latest");
            });
        });
    }

    // --- what comes over the window ---
    void open(std::unique_ptr<Over> o) {
        over = std::move(o), over->on_close = [self = SafePointer<Main>(this)] { if (self) self->over = nullptr, self->grabKeyboardFocus(); };
        over->setBounds(getLocalBounds()), over->setWantsKeyboardFocus(true), addChildComponent(*over), over->setVisible(true), toasts.toFront(false);
    }
    void palette() {
        std::vector<Command> c;
        for (const auto& a : f0craft::desk::actions())
            if (a.id != cmd::palette) c.push_back({actions.name_of(a.id), actions.keys_of(a.id), [this, id = a.id] { run(id); }, !possible(a.id)});
        for (const bool high : {false, true}) c.push_back({high ? "Theme: High contrast" : "Theme: Dark", "", [this, high] { set_high_contrast(high), m.prefs->setValue("highContrast", high), setup_view.on_theme(); }, high == high_contrast()});
        c.push_back({"Calibrate latency", "", [this] { show(setup), m.calibrate(); }, !m.now || m.playing});
        for (const auto& p : kProfiles) c.push_back({std::string("Instrument: ") + p.label, "", [this, &p] { m.set_instrument(p.kind, m.key); }, m.playing || m.kind == p.kind});
        if (view == studio) {
            auto s = m.commands(), a = studio_view.arrangement.commands();
            c.insert(c.end(), std::make_move_iterator(s.begin()), std::make_move_iterator(s.end()));
            c.insert(c.end(), std::make_move_iterator(a.begin()), std::make_move_iterator(a.end()));
        }
        auto p = std::make_unique<Palette>(std::move(c));
        auto* f = &p->field;
        open(std::move(p)), f->grabKeyboardFocus();
    }
    void choose() {
        chooser = std::make_unique<juce::FileChooser>("Import a song", juce::File::getSpecialLocation(juce::File::userMusicDirectory), "*.wav;*.mp3;*.flac;*.ogg;*.m4a;*.aac;*.opus;*.aif;*.aiff;*.mid;*.midi;*.musicxml;*.mxl;*.xml;*.f0c;*.json");
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this](const juce::FileChooser& c) { if (const auto f = c.getResult(); f.existsAsFile()) m.import_file(f); });
    }

    // Keys nothing else wanted. Space plays and stops also after a click on a button, as in every DAW: a button
    // reached with Tab is pressed with Enter.
    bool keyPressed(const juce::KeyPress& k, juce::Component*) override {
        if (k.isKeyCode(juce::KeyPress::tabKey)) return keys_used(), repaint(), false;
        if (over) return over->keyPressed(k);
        if (actions.keys().keyPressed(k, nullptr)) return true;
        return view == studio && studio_view.arrangement.key(k);
    }

    // --- the actions with keys (commands.hpp) ---
    std::string name_of(juce::CommandID id) {
        auto& a = studio_view.arrangement;
        const auto* p = m.project();
        switch (id) {
            case cmd::play: return m.playing ? "Stop" : "Play";
            case cmd::record: return m.recording() ? "Stop recording" : "Record";
            case cmd::loop: return m.repeat ? "Loop off" : "Loop on";
            case cmd::edit: return m.edit ? "Practise this part" : "Edit this part";
            case cmd::save: return m.own() ? "Save the project" : a.name(id);
            case cmd::undo: return m.own() ? (p && p->can_undo() ? "Undo: " + p->undo_steps()[0].toStdString() : "Undo") : a.name(id);
            case cmd::redo: return m.own() ? (p && p->can_redo() ? "Redo: " + p->redo_steps()[0].toStdString() : "Redo") : a.name(id);
            case cmd::select_all: return m.own() ? "Select all clips" : "";
            default: return {};
        }
    }
    bool possible(juce::CommandID id) {
        const auto* p = m.project();
        switch (id) {
            case cmd::palette: case cmd::live: case cmd::studio: case cmd::setup: return true;
            case cmd::new_project: case cmd::new_recording: return !m.playing;
            case cmd::save: return m.own() || (view == studio && studio_view.arrangement.can(id));
            case cmd::undo: return m.own() ? !m.playing && p && p->can_undo() : view == studio && studio_view.arrangement.can(id);
            case cmd::redo: return m.own() ? !m.playing && p && p->can_redo() : view == studio && studio_view.arrangement.can(id);
            case cmd::import: return view == studio && m.own();
            case cmd::export_song: return view == studio && !m.playing && (m.own() || studio_view.arrangement.can(id));
            case cmd::mixer: return view == studio && m.own();
            case cmd::record: return view == studio && m.own() && (m.recording() || !m.playing);
            case cmd::play: case cmd::edit: return view == studio;
            case cmd::loop: return view == studio && !m.playing;
            case cmd::select_all: case cmd::remove: case cmd::clear: case cmd::split: case cmd::duplicate: case cmd::copy: case cmd::cut: case cmd::paste:
                if (m.own() && !studio_view.tracks.open_clip()) return view == studio && studio_view.tracks.can(id);
                [[fallthrough]];
            default: return view == studio && studio_view.arrangement.can(id);
        }
    }
    void run(juce::CommandID id) {
        if (!possible(id)) return;
        switch (id) {
            case cmd::palette: return palette();
            case cmd::live: case cmd::studio: case cmd::setup: return show(View(id - cmd::live));
            case cmd::new_project: return m.new_project();
            case cmd::new_recording: return show(studio), m.new_recording();
            case cmd::save: if (m.own()) m.save_project(); else studio_view.arrangement.act(id); return;
            case cmd::undo: return m.own() ? m.undo_project() : studio_view.arrangement.act(id);
            case cmd::redo: return m.own() ? m.redo_project() : studio_view.arrangement.act(id);
            case cmd::import: return studio_view.tracks.import_dialog();
            case cmd::export_song: return m.own() ? studio_view.tracks.export_dialog() : studio_view.arrangement.act(id);
            case cmd::mixer:
                if (m.dock == Model::mixer && m.dock_open) m.dock_open = false;
                else m.dock = Model::mixer, m.dock_open = true;
                return m.changed(Model::kDock);
            case cmd::play: return m.toggle();
            case cmd::record: return m.record();
            case cmd::loop: return m.repeat = !m.repeat, m.changed(Model::kTransport);
            case cmd::edit: return m.set_edit(!m.edit);
            case cmd::select_all: case cmd::remove: case cmd::clear: case cmd::split: case cmd::duplicate: case cmd::copy: case cmd::cut: case cmd::paste:
                if (m.own() && !studio_view.tracks.open_clip()) return studio_view.tracks.act(id);
                [[fallthrough]];
            default: return studio_view.arrangement.act(id);
        }
    }

    void frame() {
        ++frames;
        m.frame(), studio_view.frame(), live_view.frame(), toasts.frame();
        if (frames % 6 == 0) { if (setup_view.isVisible()) setup_view.frame(); if (status().text + latency() != topbar_shown) make_topbar(); }
        if (check != juce::File()) run_check();
    }
    void run_check() {
        const auto now = juce::Time::getMillisecondCounterHiRes();
        auto& a = studio_view.arrangement;
        if (!started) started = now;
        if (!from) {  // ready: the song drawn, its recording's outline read, the library's answers here
            if (now - started < (m.part ? 2500 : 6000)) return;
            from = now, first_frame = frames, a.paint_ms = a.worst_ms = 0, a.paints = 0;
            if (const auto* p = m.own() ? m.project() : nullptr) {  // copies of its tracks, up to --tracks
                const auto shown = Lanes::of(*p);
                for (std::size_t i = 0; !shown.empty() && shown.size() + i < std::size_t(std::max(0, tracks_for)); ++i)
                    p->edit->copyTrack(shown[i % shown.size()], te::TrackInsertPoint(nullptr, Lanes::of(*p).back()));
            }
            if (play_for > 0) m.toggle();
        }
        if (now - from < play_for * 1000 + 300) return;
        std::printf("%s; %zu parts, %zu notes shown, opened in %.0f ms; %.1f frames a second; the roll drawn %d times, %.1f ms each, %.1f ms at worst; %s; blocked: %s; note: %s\n", m.song() ? m.song()->title.c_str() : "no song", m.parts().size(),
                    m.expected().size(), m.opened_ms, double(frames - first_frame) * 1000 / (now - from), a.paints, a.paint_ms / std::max(1, a.paints), a.worst_ms, status().text.c_str(), m.blocked().c_str(), (m.message + m.library_error + m.away).c_str());
        std::fflush(stdout);
        juce::FileOutputStream out(check);
        out.setPosition(0), out.truncate();
        juce::PNGImageFormat().writeImageToStream(createComponentSnapshot(getLocalBounds()), out);
        check = juce::File();
        juce::JUCEApplication::quit();
    }
    void resized() override {
        auto r = getLocalBounds();
        if (over) over->setBounds(r);
        toasts.setBounds(r);
        topbar.setBounds(r.removeFromTop(43).reduced(14, 6)), r.removeFromTop(1);
        live_view.setBounds(r), studio_view.setBounds(r), setup_view.setBounds(r);
    }
    void paint(juce::Graphics& g) override {
        g.fillAll(colour(Token::app)), g.setColour(colour(Token::raised)), g.fillRect(0, 0, getWidth(), 43), g.setColour(colour(Token::border)), g.fillRect(0, 43, getWidth(), 1);
    }

    struct Default {  // before anything measures a text, and until the last piece is gone
        explicit Default(Look& l) { juce::LookAndFeel::setDefaultLookAndFeel(&l); }
        ~Default() { juce::LookAndFeel::setDefaultLookAndFeel(nullptr); }
    };
    Look look;
    Default as_default{look};
    Model m;
    Actions actions;  // before the views: their tips read its keys
    View view = studio;
    Row topbar{16, false};
    std::string topbar_shown;
    LiveView live_view;
    StudioView studio_view;
    SetupView setup_view;
    Toasts toasts;
    std::unique_ptr<Over> over;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::TooltipWindow tips{this, 600};
    juce::File check;
    bool checking = false;
    double started = 0, from = 0, play_for = 0;
    int tracks_for = 0;
    long frames = 0, first_frame = 0;
    juce::VBlankAttachment vblank{this, [this] { frame(); }};
};

struct Window : juce::DocumentWindow {
    explicit Window(const Args& args) : DocumentWindow("F0Craft", juce::Colours::black, allButtons) {
        auto* main = new Main(args);
        setUsingNativeTitleBar(true), setContentOwned(main, true), setResizable(true, false), setResizeLimits(900, 560, 10000, 10000);
        centreWithSize(getWidth(), getHeight());
        if (!args.has("--check")) restoreWindowStateFromString(main->m.prefs->getValue("window"));
        addKeyListener(main), setVisible(true), main->grabKeyboardFocus();
    }
    ~Window() override {
        auto* main = static_cast<Main*>(getContentComponent());
        if (!main->checking) main->m.prefs->setValue("window", getWindowStateAsString());
        removeKeyListener(main);
    }
    void closeButtonPressed() override { static_cast<Main*>(getContentComponent())->m.leave([] { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }); }
};

struct App : juce::JUCEApplication {
    const juce::String getApplicationName() override { return "F0Craft"; }
    const juce::String getApplicationVersion() override { return F0CRAFT_VERSION; }
    void initialise(const juce::String& line) override {
        if (tracktion::PluginManager::startChildProcessPluginScan(line)) return;  // started by a plugin scan: only that (plugins.hpp)
        window = std::make_unique<Window>(Args{getCommandLineParameterArray()});
    }
    void shutdown() override { window = nullptr; }
    std::unique_ptr<Window> window;
};

}  // namespace

START_JUCE_APPLICATION(App)
