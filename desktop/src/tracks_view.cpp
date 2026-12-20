#include "tracks_view.hpp"

#include "model.hpp"

#include <algorithm>
#include <cmath>

namespace f0craft::desk {

namespace {
const juce::Identifier kArm("f0_arm");
constexpr int kHead = Lanes::kHead, kRuler = Lanes::kRuler, kLane = Lanes::kLane;
double ms() { return juce::Time::getMillisecondCounterHiRes(); }

juce::Colour colour_of(const te::Track& t) {
    const auto c = t.getColour();
    return c.getAlpha() > 0 ? c : part_colour(part_swatch(t.getName().toLowerCase().toStdString(), t.itemID.toString().toStdString()));
}
}  // namespace

// --- a track's header: its name and colour, mute, solo, arm and volume ---

struct TracksView::Header : juce::Component {
    Header(TracksView& x, te::AudioTrack& tr) : v(x), t(tr),
        mute("M", [this] { v.proj()->set_mute(t, !t.isMuted(false)); }, Button::chip), solo("S", [this] { v.proj()->set_solo(t, !t.isSolo(false)); }, Button::chip),
        arm("", [this] { v.proj()->set_arm(t, !bool(t.state[kArm])); }, Button::chip),
        volume("Volume", {-60, 6, .5, 0}, db(), [](double d) { return juce::String(d, 1).toStdString() + " dB"; },
               [](const std::string& s) { return juce::String(s).getDoubleValue(); }, [this](double d) { v.proj()->set_volume(t, float(d)); }) {
        setOpaque(true);
        mute.tip("Mute"), solo.tip("Solo"), arm.tip("Arm for recording");
        arm.ink = Token::record, arm.icon = [](juce::Graphics& g, juce::Rectangle<float> r, juce::Colour c) { g.setColour(c), g.fillEllipse(r.withSizeKeepingCentre(9, 9)); };
        for (auto* c : {&mute.it(), &solo.it(), &arm.it(), &volume.it()}) addAndMakeVisible(c);
        name.setMultiLine(false), name.setFont(font(1, true)), addChildComponent(name);
        name.onReturnKey = [this] { commit(); }, name.onEscapeKey = [this] { name.setVisible(false); }, name.onFocusLost = [this] { commit(); };
        update();
    }
    TracksView& v;
    te::AudioTrack& t;
    Button mute, solo, arm;
    Value volume;
    juce::TextEditor name;
    bool dragged = false;

    void commit() {
        if (!name.isVisible()) return;
        name.setVisible(false);
        if (name.getText().isNotEmpty() && name.getText() != t.getName()) v.proj()->rename_track(t, name.getText());
    }
    void rename() { name.setText(t.getName(), false), name.setVisible(true), name.grabKeyboardFocus(), name.selectAll(); }
    void mouseDown(const juce::MouseEvent& e) override {
        dragged = false;
        if (e.mods.isPopupMenu()) v.menu(&t);
    }
    void mouseDrag(const juce::MouseEvent& e) override { if (!e.mods.isPopupMenu() && std::abs(e.getDistanceFromDragStartY()) > 6) dragged = true; }
    void mouseUp(const juce::MouseEvent& e) override {
        if (!dragged || e.mods.isPopupMenu()) return;
        const int to = (e.getEventRelativeTo(&v.header_box).y + v.lanes.scroll_y) / kLane;
        if (to >= 0 && to < int(v.lanes.tracks.size())) v.proj()->move_track(t, to);
    }
    void mouseDoubleClick(const juce::MouseEvent&) override { rename(); }

    float db() const { auto* p = t.getVolumePlugin(); return p ? p->getVolumeDb() : 0; }
    void update() { mute.lit(t.isMuted(false)), solo.lit(t.isSolo(false)), arm.lit(bool(t.state[kArm])), volume.set(db()), repaint(); }
    void resized() override {
        int x = 14;
        for (auto* b : {&mute, &solo, &arm}) b->setBounds(x, 34, 26, 24), x += 30;
        volume.setBounds(x + 2, 34, getWidth() - x - 12, 24);
        name.setBounds(10, 5, getWidth() - 18, 24);
    }
    void paint(juce::Graphics& g) override {
        g.fillAll(colour(Token::raised));
        g.setColour(colour_of(t)), g.fillRect(0, 0, 5, getHeight() - 1);
        g.setColour(colour(Token::text)), g.setFont(font(1, true));
        g.drawText(t.getName(), juce::Rectangle<int>(14, 6, getWidth() - 22, 22), juce::Justification::centredLeft, true);
        g.setColour(colour(Token::border)), g.fillRect(0, getHeight() - 1, getWidth(), 1), g.fillRect(getWidth() - 1, 0, 1, getHeight());
    }
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override { v.wheel(e, w); }
};

// --- everything that stands still while the song plays: ruler, lanes, clips, loop ---

struct TracksView::Still : juce::Component {
    explicit Still(TracksView& x) : v(x) {
        setBufferedToImage(true), setOpaque(true), setRepaintsOnMouseActivity(false);
        setTitle("Tracks"), setDescription("Every track on one timeline. Ctrl and the wheel zoom; double-click a part to see its notes.");
    }
    TracksView& v;

    void paint(juce::Graphics& g) override {
        const auto began = ms();
        draw(g);
        const double took = ms() - began;
        v.paint_ms += took, v.worst_ms = std::max(v.worst_ms, took), ++v.paints;
    }
    void draw(juce::Graphics& g) {
        const int w = getWidth(), h = getHeight();
        g.fillAll(colour(Token::lane));
        auto* e = v.edit();
        if (!e) return;
        const auto& L = v.lanes;
        const double t0 = L.line.T(kHead), t1 = L.line.T(w);
        {
            juce::Graphics::ScopedSaveState save(g);
            g.reduceClipRegion(kHead, kRuler, w - kHead, h - kRuler);
            for (std::size_t i = 0; i < L.tracks.size(); ++i) {
                const int y = L.top(i);
                if (y + kLane < kRuler || y > h) continue;
                if (i % 2) g.setColour(colour(Token::row_black)), g.fillRect(kHead, y, w - kHead, kLane);
            }
            draw_grid(g, L.line, w, float(kRuler), float(h));
            for (std::size_t i = 0; i < L.tracks.size(); ++i) {
                const int y = L.top(i);
                if (y + kLane < kRuler || y > h) continue;
                g.setColour(colour(Token::border)), g.fillRect(kHead, y + kLane - 1, w - kHead, 1);
                const auto c = colour_of(*L.tracks[i]);
                for (auto* clip : L.tracks[i]->getClips()) draw_clip(g, *clip, c, float(y), t0, t1);
            }
        }
        {
            juce::Graphics::ScopedSaveState save(g);
            g.reduceClipRegion(kHead, 0, w - kHead, h);
            draw_ruler(g, L.line, w, kRuler);
            auto& tr = e->getTransport();
            if (tr.looping.get()) {
                const auto r = tr.getLoopRange();
                draw_loop(g, L.line, r.getStart().inSeconds(), r.getEnd().inSeconds(), float(kRuler), float(h));
            }
        }
        g.setColour(colour(Token::raised)), g.fillRect(0, 0, kHead, h);
        g.setColour(colour(Token::text)), g.setFont(font(1, true)), g.drawText("Bar", juce::Rectangle<int>(10, 0, kHead - 14, kRuler), juce::Justification::centredLeft, false);
        g.setColour(colour(Token::border)), g.fillRect(0, kRuler - 1, w, 1), g.fillRect(kHead - 1, 0, 1, h);
    }
    void draw_clip(juce::Graphics& g, te::Clip& c, juce::Colour col, float top, double t0, double t1) {
        const auto& L = v.lanes;
        const auto r = c.getPosition().time;
        const double s = r.getStart().inSeconds(), e = r.getEnd().inSeconds();
        if (e < t0 || s > t1) return;
        const float x0 = L.line.X(s), x1 = L.line.X(e);
        const juce::Rectangle<float> box(x0 + 1, top + 2, std::max(2.0f, x1 - x0 - 2), kLane - 5);
        g.setColour(col.withAlpha(.22f)), g.fillRoundedRectangle(box, 4);
        g.setColour(col), g.drawRoundedRectangle(box, 4, 1);
        const float from = std::max(box.getX(), float(kHead)), to = std::min(box.getRight(), float(getWidth()));
        if (to - from > 30) {
            g.setColour(colour(Token::text)), g.setFont(font(11 / kRem, true));
            g.drawText(c.getName(), juce::Rectangle<float>(from + 6, top + 3, to - from - 10, 15), juce::Justification::centredLeft, true);
        }
        const auto body = juce::Rectangle<float>(from, top + 19, to - from, kLane - 25);
        if (body.getWidth() < 1) return;
        if (auto* wave = dynamic_cast<te::WaveAudioClip*>(&c)) {
            auto& th = v.thumbs[c.itemID.toString()];
            if (!th) th = std::make_unique<te::SmartThumbnail>(v.shown->engine, wave->getAudioFile(), *this, v.edit());
            const double off = c.getPosition().offset.inSeconds();
            g.setColour(colour(Token::wave));
            th->drawChannels(g, body.toNearestInt(), {te::TimePosition::fromSeconds(L.line.T(from) - s + off), te::TimePosition::fromSeconds(L.line.T(to) - s + off)}, 1.0f);
        } else if (auto* midi = dynamic_cast<te::MidiClip*>(&c)) {
            const auto& notes = midi->getSequence().getNotes();
            if (notes.isEmpty()) return;
            int lo = 127, hi = 0;
            for (auto* n : notes) lo = std::min(lo, n->getNoteNumber()), hi = std::max(hi, n->getNoteNumber());
            const float rows = float(hi - lo + 1), rh = std::min(4.0f, body.getHeight() / rows), y0 = body.getCentreY() - rows * rh / 2;
            const auto& ts = v.edit()->tempoSequence;
            const auto start = midi->getContentStartBeat();
            const double a0 = std::max(s, t0), a1 = std::min(e, t1);
            juce::RectangleList<float> bars;
            for (auto* n : notes) {
                const double a = ts.toTime(start + te::BeatDuration::fromBeats(n->getStartBeat().inBeats())).inSeconds();
                if (a > a1) continue;
                const double b = ts.toTime(start + te::BeatDuration::fromBeats(n->getStartBeat().inBeats() + n->getLengthBeats().inBeats())).inSeconds();
                if (b < a0) continue;
                const float x = L.line.X(a);
                bars.addWithoutMerging({x, y0 + float(hi - n->getNoteNumber()) * rh, std::max(1.0f, L.line.X(b) - x - 1), std::max(1.0f, rh - (rh > 2 ? 1 : 0))});
            }
            juce::Graphics::ScopedSaveState save(g);
            g.reduceClipRegion(body.toNearestInt());
            g.setColour(col), g.fillRectList(bars);
        }
    }
    void mouseDown(const juce::MouseEvent& e) override { if (e.mods.isPopupMenu()) v.menu(nullptr); }
    void mouseDoubleClick(const juce::MouseEvent& e) override {
        if (auto* c = dynamic_cast<te::MidiClip*>(v.lanes.clip_at(e.position))) v.open(c);
    }
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override { v.wheel(e, w); }
};

// --- the playhead, over the lanes and the notes ---

struct TracksView::Live : juce::Component {
    explicit Live(TracksView& x) : v(x) { setInterceptsMouseClicks(false, false); }
    TracksView& v;
    float drawn = -1e9f;
    void move(float x) {
        if (x == drawn) return;
        const auto strip = [&](float at) { return juce::Rectangle<float>(at - 3, 0, 6, float(getHeight())).getSmallestIntegerContainer(); };
        repaint(strip(drawn)), drawn = x, repaint(strip(drawn));
    }
    void paint(juce::Graphics& g) override {
        if (drawn < kHead || drawn > float(getWidth())) return;
        const float h = float(getHeight());
        g.setColour(colour(Token::app)), g.fillRect(drawn - 2, 0.0f, 4.0f, h), g.setColour(colour(Token::playhead)), g.fillRect(drawn - 1, 0.0f, 2.0f, h);
    }
};

// --- a part's notes, below the lanes; read only for now ---

struct TracksView::Roll : juce::Component {
    explicit Roll(TracksView& x) : v(x), close("Close", [this] { v.open(nullptr); }) {
        setBufferedToImage(true), setOpaque(true), addAndMakeVisible(close);
        setTitle("Notes of the part"), setDescription("Read only");
    }
    TracksView& v;
    Button close;
    void resized() override { close.setBounds(10, getHeight() - 36, close.wanted_width(), 26); }
    void paint(juce::Graphics& g) override {
        const int w = getWidth(), h = getHeight(), keys = 34;
        g.fillAll(colour(Token::lane));
        if (!v.opened || !v.edit()) return;
        const auto& notes = v.opened->getSequence().getNotes();
        int lo = 60, hi = 72;
        if (!notes.isEmpty()) {
            lo = 127, hi = 0;
            for (auto* n : notes) lo = std::min(lo, n->getNoteNumber()), hi = std::max(hi, n->getNoteNumber());
        }
        lo -= 2, hi += 2;
        const float top = 2, row = std::max(2.0f, (float(h) - top) / float(hi - lo + 1));
        const auto Y = [&](int p) { return top + float(hi - p) * row; };
        const auto& L = v.lanes;
        const double t0 = L.line.T(kHead), t1 = L.line.T(w);
        const auto* track = v.opened->getTrack();
        const auto col = track ? colour_of(*track) : colour(Token::text);
        {
            juce::Graphics::ScopedSaveState save(g);
            g.reduceClipRegion(kHead, 0, w - kHead, h);
            for (int p = lo; p <= hi; ++p) if (black_key(p)) g.setColour(colour(Token::row_black)), g.fillRect(float(kHead), Y(p), float(w - kHead), row);
            draw_grid(g, L.line, w, 0, float(h));
            const auto& ts = v.edit()->tempoSequence;
            const auto start = v.opened->getContentStartBeat();
            g.setColour(col);
            for (auto* n : notes) {
                const double a = ts.toTime(start + te::BeatDuration::fromBeats(n->getStartBeat().inBeats())).inSeconds();
                const double b = ts.toTime(start + te::BeatDuration::fromBeats(n->getStartBeat().inBeats() + n->getLengthBeats().inBeats())).inSeconds();
                if (a > t1 || b < t0) continue;
                const float x = L.line.X(a), ww = std::max(3.0f, L.line.X(b) - x - 1);
                g.fillRoundedRectangle(x, Y(n->getNoteNumber()) + .5f, ww, std::max(1.0f, row - 1), std::min(2.0f, ww / 2));
            }
        }
        g.setColour(colour(Token::raised)), g.fillRect(0, 0, kHead, h);
        for (int p = lo; p <= hi; ++p) {
            const bool black = black_key(p);
            g.setColour(colour(black ? Token::key_black : Token::key_white)), g.fillRect(float(kHead - keys), Y(p), float(keys), row - (black ? 0 : 1));
        }
        g.setColour(col), g.fillRect(0, 0, 5, h);
        g.setColour(colour(Token::text)), g.setFont(font(1, true));
        g.drawText(v.opened->getName(), juce::Rectangle<int>(14, 8, kHead - keys - 20, 20), juce::Justification::centredLeft, true);
        g.setColour(colour(Token::muted)), g.setFont(font(11 / kRem));
        g.drawText("Read only", juce::Rectangle<int>(14, 28, kHead - keys - 20, 16), juce::Justification::centredLeft, true);
        g.setColour(colour(Token::border)), g.fillRect(0, 0, w, 1), g.fillRect(kHead - 1, 0, 1, h);
    }
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override { v.wheel(e, w); }
};

// --- the whole ---

TracksView::TracksView(Model& x) : m(x), still(std::make_unique<Still>(*this)), live(std::make_unique<Live>(*this)), roll(std::make_unique<Roll>(*this)) {
    follow_back = std::make_unique<Button>("Follow is off: back to the playhead", [this] { follow_on(true); });
    addAndMakeVisible(*still), addChildComponent(*roll), addAndMakeVisible(header_box), addAndMakeVisible(*live), addAndMakeVisible(bar_x), addAndMakeVisible(bar_y), addChildComponent(*follow_back);
    for (auto* b : {&bar_x, &bar_y}) b->addListener(this), b->setAutoHide(false);
}
TracksView::~TracksView() { use(nullptr); }

void TracksView::changed(int) {
    if (const Project* p = m.own() ? m.project() : nullptr; p != shown) use(p);
}
void TracksView::use(const Project* p) {
    if (shown) shown->edit->state.removeListener(this);
    headers.clear(), lanes.tracks.clear(), thumbs.clear(), opened = nullptr, roll->setVisible(false);
    shown = p, fresh = true, lanes.line.scroll_x = lanes.scroll_y = 0, loop_drawn = {-1, -1};
    if (p) p->edit->state.addListener(this);
    refresh(), resized();
}
void TracksView::valueTreePropertyChanged(juce::ValueTree& t, const juce::Identifier&) {
    if (!t.hasType(te::IDs::TRANSPORT)) dirty = true;  // the playhead moving is not a change
}
void TracksView::refresh() {
    const auto now = shown ? Lanes::of(*shown) : std::vector<te::AudioTrack*>{};
    if (shown) lanes.tempo_of(*shown->edit);
    if (opened && !opened->state.getParent().isValid()) opened = nullptr, roll->setVisible(false), resized();
    if (now != lanes.tracks) {
        lanes.tracks = now, headers.clear();
        for (auto* t : now) header_box.addAndMakeVisible(*headers.emplace_back(std::make_unique<Header>(*this, *t)));
        resized();
    } else {
        for (auto& h : headers) h->update();
    }
    again();
}
void TracksView::menu(te::AudioTrack* t) {
    auto* p = proj();
    if (!p) return;
    const auto n = std::to_string(lanes.tracks.size() + 1);
    std::vector<Command> c{{"Add audio track", "", [p, n] { p->add_audio_track("Audio " + n); }},
                           {"Add MIDI track", "", [p, n] { p->add_midi_track("MIDI " + n); }}};
    if (t) {
        const int i = int(std::find(lanes.tracks.begin(), lanes.tracks.end(), t) - lanes.tracks.begin());
        c.push_back({});
        c.push_back({"Rename", "", [this, i] { if (i < int(headers.size())) headers[std::size_t(i)]->rename(); }});
        c.push_back({"Duplicate", "", [p, t] { p->duplicate_track(*t); }});
        c.push_back({"Remove", "", [p, t] { p->remove_track(*t); }});
        c.push_back({"Move up", "", [p, t, i] { p->move_track(*t, i - 1); }, i == 0});
        c.push_back({"Move down", "", [p, t, i] { p->move_track(*t, i + 1); }, i + 1 >= int(lanes.tracks.size())});
        c.push_back({});
        c.push_back({t->isMuted(false) ? "Unmute" : "Mute", "", [p, t] { p->set_mute(*t, !t->isMuted(false)); }});
        c.push_back({t->isSolo(false) ? "Unsolo" : "Solo", "", [p, t] { p->set_solo(*t, !t->isSolo(false)); }});
        c.push_back({bool(t->state[kArm]) ? "Disarm" : "Arm for recording", "", [p, t] { p->set_arm(*t, !bool(t->state[kArm])); }});
        c.push_back({"Pan to centre", "", [p, t] { p->set_pan(*t, 0); }});
        c.push_back({});
        const std::pair<const char*, juce::uint32> cols[]{{"Red", 0xffe05a5a}, {"Orange", 0xffe0903a}, {"Green", 0xff5ab86a}, {"Blue", 0xff4a8fe0}, {"Purple", 0xff9a6ae0}, {"Automatic", 0}};
        for (const auto& [name, rgba] : cols) c.push_back({std::string("Colour: ") + name, "", [p, t, rgba] { p->set_track_colour(*t, juce::Colour(rgba)); }});
    }
    open_menu(c);
}
void TracksView::bring(const juce::StringArray& names, std::optional<juce::Point<int>> at) {
    auto* p = proj();
    if (!p) return;
    double t = p->song_time();
    te::AudioTrack* onto = nullptr;
    if (at) {
        const auto q = still->getLocalPoint(this, *at).toFloat();
        t = lanes.line.snap(lanes.line.T(std::max(q.x, float(kHead))), 1);
        if (const int i = lanes.index_at(q.y); i >= 0) onto = lanes.tracks[std::size_t(i)];
    }
    juce::Array<juce::File> files;
    for (const auto& n : names) files.add(juce::File(n));
    const auto r = p->add_files(files, t, onto);
    if (!r.bad.empty()) {
        juce::StringArray bad;
        for (const auto& b : r.bad) bad.add(b);
        m.toast("Could not read " + bad.joinIntoString(", ").toStdString());
    }
    if (r.was_empty && r.bpm && !r.tracks.empty() && std::abs(*r.bpm - p->bpm) > .01) {
        const double bpm = *r.bpm;
        juce::AlertWindow::showAsync(juce::MessageBoxOptions().withIconType(juce::MessageBoxIconType::QuestionIcon).withTitle("Use the file's tempo?")
                                         .withMessage("The MIDI file plays at " + juce::String(bpm, 1) + " beats a minute. The project is at " + juce::String(p->bpm, 1) + ".")
                                         .withButton("Use " + juce::String(bpm, 1), 1).withButton("Keep mine", 0),
                                     [self = juce::Component::SafePointer<TracksView>(this), bpm](int choice) {
                                         if (self && choice == 1 && self->proj()) self->proj()->set_bpm(bpm);
                                     });
    }
}
void TracksView::import_dialog() {
    if (!proj()) return;
    chooser = std::make_unique<juce::FileChooser>("Add audio or MIDI files", juce::File::getSpecialLocation(juce::File::userMusicDirectory), "*.wav;*.mp3;*.flac;*.ogg;*.m4a;*.aac;*.opus;*.aif;*.aiff;*.mid;*.midi");
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectMultipleItems, [this](const juce::FileChooser& c) {
        juce::StringArray names;
        for (const auto& f : c.getResults()) names.add(f.getFullPathName());
        if (!names.isEmpty()) bring(names, std::nullopt);
    });
}
void TracksView::again() { still->repaint(), roll->repaint(); }

void TracksView::frame() {
    if (!shown || !isShowing()) return;
    if (std::exchange(dirty, false)) refresh();
    auto& tr = shown->edit->getTransport();
    const auto lr = tr.getLoopRange();
    if (const std::pair<double, double> l{tr.looping.get() ? lr.getStart().inSeconds() : -1, lr.getEnd().inSeconds()}; l != loop_drawn) loop_drawn = l, still->repaint();
    const double t = tr.getPosition().inSeconds();
    if (follow && tr.isPlaying()) if (const auto to = lanes.line.follow(t, view_w())) scroll_to(*to, lanes.scroll_y, false);
    live->move(lanes.line.X(t));
}

int TracksView::view_w() const { return still->getWidth(); }
int TracksView::lanes_h() const { return still->getHeight(); }
double TracksView::end() const {
    double e = 8;
    for (auto* t : lanes.tracks) for (auto* c : t->getClips()) e = std::max(e, c->getPosition().time.getEnd().inSeconds());
    return e + 2;
}

void TracksView::resized() {
    auto r = getLocalBounds();
    if (r.isEmpty()) return;
    roll->setVisible(opened != nullptr);
    if (opened) roll->setBounds(r.removeFromBottom(std::clamp(r.getHeight() * 2 / 5, 120, 360)));
    const bool need_x = kHead + end() * lanes.line.pps > r.getWidth(), need_y = kRuler + lanes.height() > r.getHeight() - (need_x ? 10 : 0);
    bar_x.setVisible(need_x), bar_y.setVisible(need_y);
    still->setBounds(r.withTrimmedBottom(need_x ? 10 : 0).withTrimmedRight(need_y ? 10 : 0));
    const auto s = still->getBounds();
    bar_x.setBounds(s.getX() + kHead, s.getBottom(), s.getWidth() - kHead, 10), bar_y.setBounds(s.getRight(), s.getY(), 10, s.getHeight());
    header_box.setBounds(s.getX(), s.getY() + kRuler, kHead, std::max(0, s.getHeight() - kRuler));
    live->setBounds(opened ? s.getUnion(roll->getBounds()).withWidth(s.getWidth()) : s);
    follow_back->setBounds(s.getRight() - follow_back->wanted_width() - 14, s.getBottom() - 40, follow_back->wanted_width(), 26);
    if (fresh && shown && view_w() > kHead + 8) fresh = false, lanes.line.pps = Timeline::clamp_pps((view_w() - kHead - 8) / end());
    scroll_to(lanes.line.scroll_x, lanes.scroll_y, false);
    for (std::size_t i = 0; i < headers.size(); ++i) headers[i]->setBounds(0, int(i) * kLane - lanes.scroll_y, kHead, kLane);
}

void TracksView::scroll_to(double x, double y, bool by_hand) {
    auto& l = lanes.line;
    const int nx = std::clamp(int(std::lround(x)), 0, l.most(end(), view_w())), ny = std::clamp(int(std::lround(y)), 0, std::max(0, lanes.height() - (lanes_h() - kRuler)));
    // Scrolled away by hand while the playhead runs: stop following, and say so.
    if (by_hand && nx != l.scroll_x && follow && shown && shown->playing()) follow_on(false);
    if (nx != l.scroll_x || ny != lanes.scroll_y) {
        const bool down = ny != lanes.scroll_y;
        l.scroll_x = nx, lanes.scroll_y = ny, again();
        if (down) for (std::size_t i = 0; i < headers.size(); ++i) headers[i]->setTopLeftPosition(0, int(i) * kLane - ny);
    }
    bar_x.setRangeLimits(0, end() * l.pps, juce::dontSendNotification), bar_x.setCurrentRange(nx, view_w() - kHead, juce::dontSendNotification);
    bar_y.setRangeLimits(0, lanes.height(), juce::dontSendNotification), bar_y.setCurrentRange(ny, lanes_h() - kRuler, juce::dontSendNotification);
}
void TracksView::zoom(double f, double px) {
    if (!shown) return;
    lanes.line.zoom(f, px, view_w());
    const int want = lanes.line.scroll_x;
    resized(), scroll_to(want, lanes.scroll_y, false), again();
}
void TracksView::wheel(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) {
    if (e.mods.isCtrlDown() || e.mods.isCommandDown()) return zoom(w.deltaY > 0 ? 1.25 : 0.8, e.getEventRelativeTo(still.get()).position.x);
    const double step = 300;
    auto& l = lanes.line;
    if (e.mods.isShiftDown()) scroll_to(l.scroll_x - (w.deltaY + w.deltaX) * step, lanes.scroll_y, true);
    else scroll_to(l.scroll_x - w.deltaX * step, lanes.scroll_y - w.deltaY * step, true);
}
void TracksView::follow_on(bool on) { follow = on, follow_back->setVisible(!on); }
void TracksView::open(te::MidiClip* c) {
    opened = c;
    resized(), roll->repaint();
}

}  // namespace f0craft::desk
