#include "tracks_view.hpp"

#include "commands.hpp"
#include "model.hpp"

#include <algorithm>
#include <cmath>

namespace f0craft::desk {

namespace {
const juce::Identifier kArm("f0_arm");
constexpr int kHead = Lanes::kHead, kRuler = Lanes::kRuler, kLane = Lanes::kLane, kBar = Lanes::kBar, kTempo = Lanes::kTempo, kAuto = Lanes::kAuto;
double ms() { return juce::Time::getMillisecondCounterHiRes(); }

juce::String name_of(const te::AutomatableParameter& a) {
    auto* pl = a.getPlugin();
    return !pl || dynamic_cast<te::VolumeAndPanPlugin*>(pl) ? a.getParameterName() : pl->getName() + ": " + a.getParameterName();
}
// In an automation lane from `top`: where a value is, and back.
float y_of(const te::AutomatableParameter& a, float v, float top) { return top + kAuto - 6 - a.valueRange.convertTo0to1(a.getValueRange().clipValue(v)) * (kAuto - 12); }
float value_at(const te::AutomatableParameter& a, float y, float top) { return a.valueRange.convertFrom0to1(std::clamp((top + kAuto - 6 - y) / (kAuto - 12), 0.0f, 1.0f)); }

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
        const int to = v.lanes.index_at(float(e.getEventRelativeTo(&v.header_box).y + kRuler));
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
        const auto& L = v.lanes;
        if (const auto i = std::size_t(std::find(L.tracks.begin(), L.tracks.end(), &t) - L.tracks.begin()); i < L.autos.size())
            for (std::size_t k = 0; k < L.autos[i].size(); ++k) {
                const int y = kLane + int(k) * kAuto;
                g.setColour(colour(Token::border)), g.fillRect(14, y - 1, getWidth() - 14, 1);
                g.setColour(colour(Token::muted)), g.setFont(font());
                g.drawText(name_of(*L.autos[i][k]), juce::Rectangle<int>(14, y + 4, getWidth() - 22, 18), juce::Justification::centredLeft, true);
                g.drawText(L.autos[i][k]->getCurrentValueAsStringWithLabel(), juce::Rectangle<int>(14, y + 22, getWidth() - 22, 18), juce::Justification::centredLeft, true);
            }
        g.setColour(colour(Token::border)), g.fillRect(0, getHeight() - 1, getWidth(), 1), g.fillRect(getWidth() - 1, 0, 1, getHeight());
    }
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override { v.wheel(e, w); }
};

// --- everything that stands still while the song plays: ruler, lanes, clips, loop ---

struct TracksView::Still : juce::Component {
    explicit Still(TracksView& x) : v(x) {
        setBufferedToImage(true), setOpaque(true), setRepaintsOnMouseActivity(false);
        setTitle("Tracks"), setDescription("Every track on one timeline. Drag a clip to move it, an edge to trim it, the lower right corner to loop it; Alt to copy or leave the grid. Ctrl and the wheel zoom; double-click a part to see its notes. In an automation lane, click to add a point, drag to move it, right-click to remove it; click the tempo lane to change the tempo or metre.");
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
                if (y + L.row(i) < kRuler || y > h) continue;
                if (i % 2) g.setColour(colour(Token::row_black)), g.fillRect(kHead, y, w - kHead, L.row(i));
            }
            draw_grid(g, L.line, w, float(kRuler), float(h));
            for (std::size_t i = 0; i < L.tracks.size(); ++i) {
                const int y = L.top(i);
                if (y + L.row(i) < kRuler || y > h) continue;
                g.setColour(colour(Token::border)), g.fillRect(kHead, y + L.row(i) - 1, w - kHead, 1);
                const auto c = colour_of(*L.tracks[i]);
                for (auto* clip : L.tracks[i]->getClips()) draw_clip(g, *clip, c, float(y), t0, t1);
                if (i < L.autos.size())
                    for (std::size_t k = 0; k < L.autos[i].size(); ++k) draw_auto(g, *L.autos[i][k], float(y + kLane + int(k) * kAuto), w, c);
            }
        }
        {
            juce::Graphics::ScopedSaveState save(g);
            g.reduceClipRegion(kHead, 0, w - kHead, h);
            draw_ruler(g, L.line, w, kBar);
            g.setColour(colour(Token::raised)), g.fillRect(kHead, kBar, w - kHead, kTempo);
            g.setFont(font());
            for (const auto& c : v.shown->tempo_changes()) {
                const float x = std::round(L.line.X(v.shown->bar_time(c.bar) / v.shown->speed()));
                g.setColour(colour(Token::text)), g.fillRect(x, float(kBar + 3), 1.0f, float(kTempo - 6));
                g.drawText(juce::String(c.bpm, std::abs(c.bpm - std::round(c.bpm)) < .05 ? 0 : 1) + " bpm, " + juce::String(c.num) + "/" + juce::String(c.den),
                           juce::Rectangle<float>(x + 4, float(kBar), 200, float(kTempo)), juce::Justification::centredLeft, false);
            }
            auto& tr = e->getTransport();
            if (tr.looping.get()) {
                const auto r = tr.getLoopRange();
                draw_loop(g, L.line, r.getStart().inSeconds(), r.getEnd().inSeconds(), float(kRuler), float(h));
            }
        }
        if (drag.kind == box && drag.moved) {
            const auto r = juce::Rectangle<float>(drag.from, drag.to);
            g.setColour(colour(Token::text).withAlpha(.08f)), g.fillRect(r), g.setColour(colour(Token::text).withAlpha(.5f)), g.drawRect(r, 1);
        }
        g.setColour(colour(Token::raised)), g.fillRect(0, 0, kHead, h);
        g.setColour(colour(Token::text)), g.setFont(font(1, true)), g.drawText("Bar", juce::Rectangle<int>(10, 0, kHead - 14, kBar), juce::Justification::centredLeft, false);
        g.setFont(font()), g.drawText("Tempo and metre", juce::Rectangle<int>(10, kBar, kHead - 14, kTempo), juce::Justification::centredLeft, false);
        g.setColour(colour(Token::border)), g.fillRect(0, kBar - 1, w, 1), g.fillRect(0, kRuler - 1, w, 1), g.fillRect(kHead - 1, 0, 1, h);
    }
    // A parameter's points joined by lines, held flat before the first and after the last.
    void draw_auto(juce::Graphics& g, te::AutomatableParameter& a, float top, int w, juce::Colour col) {
        const auto& L = v.lanes;
        const auto& c = a.getCurve();
        g.setColour(colour(Token::border)), g.fillRect(float(kHead), top + kAuto - 1, float(w - kHead), 1.0f);
        const int n = c.getNumPoints();
        if (n == 0) return g.setColour(col.withAlpha(.4f)), g.fillRect(float(kHead), y_of(a, a.getCurrentValue(), top), float(w - kHead), 1.0f);
        const auto x_of = [&](int k) { return L.line.X(te::toTime(c.getPointPosition(k), v.edit()->tempoSequence).inSeconds()); };
        juce::Path line;
        line.startNewSubPath(std::min(float(kHead), x_of(0)), y_of(a, c.getPointValue(0), top));
        for (int k = 0; k < n; ++k) line.lineTo(x_of(k), y_of(a, c.getPointValue(k), top));
        line.lineTo(std::max(float(w), x_of(n - 1)), y_of(a, c.getPointValue(n - 1), top));
        g.setColour(col), g.strokePath(line, juce::PathStrokeType(1.5f));
        for (int k = 0; k < n; ++k)
            if (const float x = x_of(k); x > float(kHead) - 4 && x < float(w) + 4) g.fillEllipse(x - 3.5f, y_of(a, c.getPointValue(k), top) - 3.5f, 7, 7);
    }
    // The point of `a` near p, or -1.
    int point_near(te::AutomatableParameter& a, juce::Point<float> p, float top) const {
        const auto& c = a.getCurve();
        for (int k = 0; k < c.getNumPoints(); ++k)
            if (juce::Point<float>(v.lanes.line.X(te::toTime(c.getPointPosition(k), v.edit()->tempoSequence).inSeconds()), y_of(a, c.getPointValue(k), top)).getDistanceFrom(p) <= 6) return k;
        return -1;
    }
    void draw_clip(juce::Graphics& g, te::Clip& c, juce::Colour col, float top, double t0, double t1) {
        const auto& L = v.lanes;
        const auto r = c.getPosition().time;
        const double s = r.getStart().inSeconds(), e = r.getEnd().inSeconds();
        if (e < t0 || s > t1) return;
        const float x0 = L.line.X(s), x1 = L.line.X(e);
        const juce::Rectangle<float> box(x0 + 1, top + 2, std::max(2.0f, x1 - x0 - 2), kLane - 5);
        g.setColour(col.withAlpha(.22f)), g.fillRoundedRectangle(box, 4);
        if (L.has(&c)) g.setColour(colour(Token::text)), g.drawRoundedRectangle(box, 4, 2);
        else g.setColour(col), g.drawRoundedRectangle(box, 4, 1);
        if (c.isLooping()) {  // where it starts again
            const double len = c.getLoopLength().inSeconds();
            g.setColour(col);
            for (double at = s + len; len > .01 && at < e - .001; at += len) g.fillRect(L.line.X(at) - .5f, box.getY(), 1.0f, box.getHeight());
        }
        if (auto* a = dynamic_cast<te::AudioClipBase*>(&c)) {
            g.setColour(colour(Token::text).withAlpha(.6f));
            if (const double fi = a->getFadeIn().inSeconds(); fi > 0) g.drawLine(x0 + 1, box.getBottom(), L.line.X(s + fi), box.getY(), 1);
            if (const double fo = a->getFadeOut().inSeconds(); fo > 0) g.drawLine(L.line.X(e - fo), box.getY(), x1 - 1, box.getBottom(), 1);
        }
        const float from = std::max(box.getX(), float(kHead)), to = std::min(box.getRight(), float(getWidth()));
        if (to - from > 30) {
            g.setColour(colour(Token::text)), g.setFont(font(11 / kRem, true));
            g.drawText(c.getName(), juce::Rectangle<float>(from + 6, top + 3, to - from - 10, 15), juce::Justification::centredLeft, true);
        }
        if (const auto* j = v.separating ? v.separating->of(c) : nullptr) {  // being taken apart: how far, under its stretch
            const float a = std::max(L.line.X(j->from), box.getX()) + 3, b = std::min(L.line.X(j->to), box.getRight()) - 3;
            const juce::Rectangle<float> bar(a, box.getBottom() - 7, std::max(0.0f, b - a), 4);
            g.setColour(colour(Token::text).withAlpha(.25f)), g.fillRect(bar);
            g.setColour(colour(Token::text)), g.fillRect(bar.withWidth(bar.getWidth() * float(j->progress)));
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
    // --- clips: select, move, trim, loop, fade ---
    enum Kind { none, move, start, end, loop, fade_in, fade_out, box, point };
    struct Orig { te::Clip::Ptr c; double s; int lane; };
    struct {
        Kind kind = none;
        te::AutomatableParameter::Ptr param;  // of the point dragged
        int index = -1;
        float lane_top = 0;
        bool moved = false, copy = false;
        juce::Point<float> from, to;
        te::Clip::Ptr lead;
        std::vector<Orig> origs;
        std::vector<te::Clip::Ptr> base;
        int lanes = 0;
        juce::String why;
    } drag;

    int lane_of(const te::Clip& c) const {
        const auto& t = v.lanes.tracks;
        return int(std::find(t.begin(), t.end(), c.getTrack()) - t.begin());
    }
    Kind zone(te::Clip& c, juce::Point<float> p) const {
        const auto& L = v.lanes;
        const auto r = c.getPosition().time;
        const double s = r.getStart().inSeconds(), e = r.getEnd().inSeconds();
        const float x0 = L.line.X(s), x1 = L.line.X(e), top = float(L.top(std::size_t(lane_of(c))));
        if (auto* a = dynamic_cast<te::AudioClipBase*>(&c); a && p.y < top + 14) {
            if (std::abs(p.x - L.line.X(s + a->getFadeIn().inSeconds())) <= 6 && p.x < (x0 + x1) / 2) return fade_in;
            if (std::abs(p.x - L.line.X(e - a->getFadeOut().inSeconds())) <= 6) return fade_out;
        }
        const float edge = std::min(6.0f, (x1 - x0) / 4);
        if (p.x <= x0 + edge) return start;
        if (p.x >= x1 - edge) return p.y > top + kLane / 2.0f ? loop : end;
        return move;
    }
    void mouseMove(const juce::MouseEvent& e) override {
        using C = juce::MouseCursor;
        auto* c = e.position.y < kRuler ? nullptr : v.lanes.clip_at(e.position);
        const auto k = c ? zone(*c, e.position) : none;
        setMouseCursor(k == start || k == end ? C::LeftRightResizeCursor : k == loop ? C::RightEdgeResizeCursor : k == fade_in || k == fade_out ? C::UpDownLeftRightResizeCursor : C::NormalCursor);
    }
    void mouseDown(const juce::MouseEvent& e) override {
        auto& L = v.lanes;
        const auto p = e.position;
        drag = {};
        if (p.x >= kHead && p.y >= kBar && p.y < kRuler) return v.tempo_menu(L.line.T(p.x));
        int lane_top = 0;
        if (auto* a = p.x >= kHead ? L.auto_at(p.y, &lane_top) : nullptr; a && v.proj()) {  // a point: add, move, or remove (right-click)
            const int k = point_near(*a, p, float(lane_top));
            if (e.mods.isPopupMenu()) { if (k >= 0) v.proj()->remove_point(*a, k); return; }
            drag.kind = point, drag.param = a, drag.lane_top = float(lane_top), drag.moved = true;
            v.proj()->drag_begin(k < 0 ? "Add point" : "Move point");
            drag.index = k >= 0 ? k : v.proj()->add_point(*a, L.snap(L.line.T(p.x), e.mods.isAltDown()), value_at(*a, p.y, float(lane_top)));
            return;
        }
        auto* c = p.y < kRuler ? nullptr : L.clip_at(p);
        if (e.mods.isPopupMenu()) {
            if (!c) return v.menu(nullptr);
            if (!L.has(c)) L.click(c, false), repaint();
            return v.clip_menu(L.snap(L.line.T(p.x), e.mods.isAltDown()));
        }
        if (p.x < kHead || p.y < kRuler || !v.proj()) return;
        drag.from = drag.to = p;
        if (!c) { drag.kind = box, drag.base = e.mods.isShiftDown() ? L.picked : std::vector<te::Clip::Ptr>{}; return; }
        if (e.mods.isShiftDown()) return L.click(c, true), repaint();
        L.click(c, false), repaint();
        drag.kind = zone(*c, p), drag.lead = c, drag.copy = drag.kind == move && e.mods.isAltDown();
        for (auto* x : drag.kind == move ? L.selected() : std::vector<te::Clip*>{c}) drag.origs.push_back({x, x->getPosition().getStart().inSeconds(), lane_of(*x)});
    }
    void mouseDrag(const juce::MouseEvent& e) override {
        auto* p = v.proj();
        auto& L = v.lanes;
        if (!p || drag.kind == none) return;
        const auto q = e.position;
        if (drag.kind == point) {
            drag.index = p->move_point(*drag.param, drag.index, L.snap(L.line.T(q.x), e.mods.isAltDown()), value_at(*drag.param, q.y, drag.lane_top));
            return;
        }
        if (drag.kind == box) return drag.moved = true, drag.to = q, L.box(juce::Rectangle<float>(drag.from, drag.to), drag.base), repaint();
        if (!drag.moved) {
            if (q.getDistanceFrom(drag.from) < 4) return;
            drag.moved = true;
            static const char* const names[]{"", "Move clip", "Trim clip", "Trim clip", "Loop clip", "Fade", "Fade", "", ""};
            p->drag_begin(drag.copy ? (drag.origs.size() > 1 ? "Copy clips" : "Copy clip") : drag.kind == move && drag.origs.size() > 1 ? "Move clips" : names[drag.kind]);
            if (drag.copy) {  // move copies, leave the clips
                std::vector<te::Clip*> from;
                for (const auto& o : drag.origs) from.push_back(o.c.get());
                if (const auto made = p->duplicate(from, 0.0); made.size() == from.size()) {
                    L.picked.clear();
                    for (std::size_t k = 0; k < made.size(); ++k) {
                        if (drag.origs[k].c == drag.lead) drag.lead = made[k];
                        drag.origs[k].c = made[k], L.picked.push_back(made[k]);
                    }
                }
            }
        }
        const bool free = e.mods.isAltDown() && !drag.copy;
        auto& c = *drag.lead;
        const double t = L.snap(L.line.T(q.x), free), s = c.getPosition().getStart().inSeconds(), en = c.getPosition().getEnd().inSeconds();
        auto* a = dynamic_cast<te::AudioClipBase*>(&c);
        switch (drag.kind) {
            case start: p->trim_start(c, t); break;
            case end: p->trim_end(c, t); break;
            case loop: p->loop_to(c, t); break;
            case fade_in: if (a) p->set_fades(*a, t - s, a->getFadeOut().inSeconds()); break;
            case fade_out: if (a) p->set_fades(*a, a->getFadeIn().inSeconds(), en - t); break;
            case move: {
                const auto lead = std::find_if(drag.origs.begin(), drag.origs.end(), [&](const Orig& o) { return o.c == drag.lead; });
                if (lead == drag.origs.end()) break;
                const double shift = L.snap(lead->s + double(q.x - drag.from.x) / L.line.pps, free) - lead->s;
                int lo = int(L.tracks.size()), hi = 0;
                for (const auto& o : drag.origs) lo = std::min(lo, o.lane), hi = std::max(hi, o.lane);
                const int i = L.index_at(q.y);
                int dl = std::clamp(i >= 0 ? i - lead->lane : drag.lanes, -lo, int(L.tracks.size()) - 1 - hi);
                for (const auto& o : drag.origs)
                    if (dl != 0) if (const auto why = Project::refusal(*o.c, *L.tracks[std::size_t(o.lane + dl)]); why.isNotEmpty()) { drag.why = why, dl = drag.lanes; break; }
                drag.lanes = dl;
                for (const auto& o : drag.origs) p->move_clip(*o.c, std::max(0.0, o.s + shift), L.tracks[std::size_t(o.lane + dl)]);
                break;
            }
            default: break;
        }
    }
    void mouseUp(const juce::MouseEvent& e) override {
        auto& L = v.lanes;
        const auto k = std::exchange(drag.kind, none);
        if (k == none) return;
        if (k == point) return v.proj()->drag_end();
        if (k == box) { if (!drag.moved) L.picked = drag.base; return repaint(); }
        if (drag.moved) {
            v.proj()->drag_end();
            if (drag.why.isNotEmpty()) v.m.toast(drag.why.toStdString());
        } else if (!e.mods.isShiftDown()) {  // a plain click: that clip alone
            L.picked = {drag.lead};
        }
        repaint();
    }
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

// --- the whole ---

TracksView::TracksView(Model& x) : m(x), still(std::make_unique<Still>(*this)), live(std::make_unique<Live>(*this)) {
    follow_back = std::make_unique<Button>("Follow is off: back to the playhead", [this] { follow_on(true); });
    addAndMakeVisible(*still), addAndMakeVisible(header_box), addAndMakeVisible(*live), addAndMakeVisible(bar_x), addAndMakeVisible(bar_y), addChildComponent(*follow_back);
    for (auto* b : {&bar_x, &bar_y}) b->addListener(this), b->setAutoHide(false);
}
TracksView::~TracksView() { use(nullptr); }

void TracksView::changed(int) {
    if (const Project* p = m.own() ? m.project() : nullptr; p != shown) use(p);
}
void TracksView::use(const Project* p) {
    if (shown) shown->edit->state.removeListener(this);
    if (p != shown) exporting.reset(), export_window.reset(), separating.reset(), tempo_window.reset(), shown_autos.clear();  // an export of a project that goes is cancelled, and what it takes apart
    headers.clear(), lanes.tracks.clear(), lanes.autos.clear(), lanes.picked.clear(), thumbs.clear();
    if (opened) open(nullptr);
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
    if (opened && !opened->state.getParent().isValid()) open(nullptr);
    std::erase_if(lanes.picked, [](const te::Clip::Ptr& c) { return !c->state.getParent().isValid(); });
    std::vector<std::vector<te::AutomatableParameter*>> autos;
    for (auto* t : now) {
        auto& v = autos.emplace_back();
        if (auto it = shown_autos.find(t->itemID.toString()); it != shown_autos.end()) {
            std::erase_if(it->second, [](const te::AutomatableParameter::Ptr& a) { return !a->getPlugin() || !a->getPlugin()->state.getParent().isValid(); });
            for (auto& a : it->second) v.push_back(a.get());
        }
    }
    const bool taller = autos != lanes.autos;
    lanes.autos = std::move(autos);
    if (now != lanes.tracks) {
        lanes.tracks = now, headers.clear();
        for (auto* t : now) header_box.addAndMakeVisible(*headers.emplace_back(std::make_unique<Header>(*this, *t)));
        resized();
    } else {
        for (auto& h : headers) h->update();
        if (taller) resized();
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
        te::MidiClip* midi = nullptr;
        for (auto* x : t->getClips()) if (!midi) midi = dynamic_cast<te::MidiClip*>(x);
        c.push_back({"Practise this track", "", [this, t, midi] { practise(*t, midi); }, !midi || m.playing});
        c.push_back({});
        c.push_back({t->isMuted(false) ? "Unmute" : "Mute", "", [p, t] { p->set_mute(*t, !t->isMuted(false)); }});
        c.push_back({t->isSolo(false) ? "Unsolo" : "Solo", "", [p, t] { p->set_solo(*t, !t->isSolo(false)); }});
        c.push_back({bool(t->state[kArm]) ? "Disarm" : "Arm for recording", "", [p, t] { p->set_arm(*t, !bool(t->state[kArm])); }});
        const auto shown = t->state[juce::Identifier("f0_monitor")].toString();
        const std::pair<const char*, const char*> modes[]{{"off", "off"}, {"on", "on"}, {"auto", "automatic"}};
        for (const auto& [mode, name] : modes)
            c.push_back({std::string("Hear the input: ") + name + (shown == mode || (shown.isEmpty() && std::string(mode) == "off") ? " (now)" : ""), "",
                         [p, t, m = juce::String(mode)] { p->set_monitor(*t, m); }});
        c.push_back({"Pan to centre", "", [p, t] { p->set_pan(*t, 0); }});
        c.push_back({});
        const auto& on = shown_autos[t->itemID.toString()];
        for (auto* a : Project::automatable(*t)) {
            const bool shown = std::any_of(on.begin(), on.end(), [a](const auto& x) { return x.get() == a; });
            c.push_back({(shown ? "Hide automation: " : "Automation: ") + name_of(*a).toStdString(), "",
                         [this, t, a = te::AutomatableParameter::Ptr(a)] { if (std::find(lanes.tracks.begin(), lanes.tracks.end(), t) != lanes.tracks.end()) show_auto(*t, *a); }});
        }
        c.push_back({});
        const std::pair<const char*, juce::uint32> cols[]{{"Red", 0xffe05a5a}, {"Orange", 0xffe0903a}, {"Green", 0xff5ab86a}, {"Blue", 0xff4a8fe0}, {"Purple", 0xff9a6ae0}, {"Automatic", 0}};
        for (const auto& [name, rgba] : cols) c.push_back({std::string("Colour: ") + name, "", [p, t, rgba] { p->set_track_colour(*t, juce::Colour(rgba)); }});
    }
    open_menu(c);
}
void TracksView::clip_menu(double at) {
    const auto item = [this](juce::CommandID id) {
        std::string n = Actions::the ? Actions::the->name_of(id) : "";
        for (const auto& a : actions()) if (n.empty() && a.id == id) n = a.name;
        return Command{n, keys_of(id), [this, id] { act(id); }, !can(id)};
    };
    const auto sel = lanes.selected();
    const bool here = std::any_of(sel.begin(), sel.end(), [at](te::Clip* c) { return c->getPosition().time.reduced(te::TimeDuration::fromSeconds(.001)).contains(te::TimePosition::fromSeconds(at)); });
    std::vector<Command> c{item(cmd::split), {"Split here", "", [this, at] { if (auto* p = proj()) p->split(lanes.selected(), at); }, !here},
                           item(cmd::duplicate), item(cmd::copy), item(cmd::cut), item(cmd::paste), item(cmd::remove), {}, item(cmd::select_all)};
    std::vector<te::AudioClipBase*> faded;
    for (auto* x : sel) if (auto* a = dynamic_cast<te::AudioClipBase*>(x); a && (a->getFadeIn() > te::TimeDuration() || a->getFadeOut() > te::TimeDuration())) faded.push_back(a);
    if (!faded.empty()) c.push_back({"No fades", "", [this, faded] { if (auto* p = proj()) for (auto* a : faded) p->set_fades(*a, 0, 0); }});
    const bool sound = std::any_of(sel.begin(), sel.end(), [](te::Clip* x) { return dynamic_cast<te::AudioClipBase*>(x) != nullptr; });
    if (!sel.empty()) {
        const bool follows = Project::follows_tempo(*sel[0]);
        c.push_back({follows ? "Stay in time when the tempo changes" : "Follow tempo changes", "", [this, follows] {
            if (auto* p = proj()) for (auto* x : lanes.selected()) p->set_follows_tempo(*x, !follows);
        }});
    }
    c.push_back({});
    if (sel.size() == 1)
        if (auto* mc = dynamic_cast<te::MidiClip*>(sel[0]))
            if (auto* t = dynamic_cast<te::AudioTrack*>(mc->getTrack())) c.push_back({"Practise this track", "", [this, t, mc] { practise(*t, mc); }, m.playing});
    c.push_back({"Move by half steps…", "", [this] { shift_dialog(); }, !sound});
    c.push_back({"Separate into parts", "", [this] { separate(Separating::parts); }, !sound});
    c.push_back({"Turn into MIDI", "", [this] { separate(Separating::midi); }, !sound});
    if (separating)
        for (const auto& j : separating->jobs())
            if (std::any_of(sel.begin(), sel.end(), [&](te::Clip* x) { return x->itemID == j.clip; }))
                c.push_back({j.into == Separating::parts ? "Cancel separating" : "Cancel turning into MIDI", "", [this, key = j.key] { if (separating) separating->cancel(key); }});
    open_menu(c);
}
void TracksView::show_auto(te::AudioTrack& t, te::AutomatableParameter& a) {
    auto& on = shown_autos[t.itemID.toString()];
    if (std::erase_if(on, [&a](const auto& x) { return x.get() == &a; }) == 0) on.push_back(&a);
    refresh();
}
void TracksView::tempo_menu(double at) {
    auto* p = proj();
    if (!p) return;
    const auto bb = p->edit->tempoSequence.toBarsAndBeats(te::TimePosition::fromSeconds(std::max(0.0, at)));
    const int bar = bb.bars + (bb.beats.inBeats() * 2 > bb.numerator ? 1 : 0);  // the nearest start of a bar
    const auto ch = p->tempo_changes();
    const bool there = bar > 0 && std::any_of(ch.begin(), ch.end(), [bar](const auto& c) { return c.bar == bar; });
    const auto n = std::to_string(bar + 1);
    std::vector<Command> c{{"Change tempo or metre from bar " + n, "", [this, bar] { tempo_dialog(bar); }}};
    if (there) c.push_back({"Remove the change at bar " + n, "", [p, bar] { p->remove_tempo_change(bar); }});
    open_menu(c);
}
void TracksView::tempo_dialog(int bar) {
    auto* p = proj();
    if (!p) return;
    Project::TempoChange now{0, p->bpm, 4, 4};
    for (const auto& c : p->tempo_changes()) if (c.bar <= bar) now = c;
    tempo_window = std::make_unique<juce::AlertWindow>("Tempo and metre", "From bar " + juce::String(bar + 1), juce::MessageBoxIconType::NoIcon, this);
    tempo_window->addTextEditor("bpm", juce::String(now.bpm, std::abs(now.bpm - std::round(now.bpm)) < .05 ? 0 : 1), "Tempo (bpm)");
    tempo_window->addTextEditor("metre", juce::String(now.num) + "/" + juce::String(now.den), "Metre");
    tempo_window->addButton("Change", 1, juce::KeyPress(juce::KeyPress::returnKey));
    tempo_window->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    tempo_window->enterModalState(true, juce::ModalCallbackFunction::create([this, bar](int r) {
        if (r != 1 || !tempo_window) return;
        const double bpm = tempo_window->getTextEditorContents("bpm").getDoubleValue();
        const auto metre = tempo_window->getTextEditorContents("metre");
        const int num = metre.upToFirstOccurrenceOf("/", false, false).getIntValue(), den = metre.fromFirstOccurrenceOf("/", false, false).getIntValue();
        if (bpm < 20 || bpm > 300 || num < 1 || num > 32 || (den != 2 && den != 4 && den != 8 && den != 16)) return m.toast("A tempo from 20 to 300 bpm, and a metre such as 3/4");
        if (auto* pr = proj()) pr->set_tempo_change(bar, bpm, num, den);
    }), false);
}
void TracksView::shift_dialog() {
    std::vector<te::AudioClipBase::Ptr> clips;
    for (auto* c : lanes.selected()) if (auto* a = dynamic_cast<te::AudioClipBase*>(c)) clips.push_back(a);
    if (clips.empty() || !proj()) return;
    shift_window = std::make_unique<juce::AlertWindow>("Move by half steps", "Higher or lower at the same speed", juce::MessageBoxIconType::NoIcon, this);
    shift_window->addTextEditor("by", juce::String(juce::roundToInt(clips[0]->getPitchChange())), "Half steps (-24 to 24)");
    shift_window->addButton("Move", 1, juce::KeyPress(juce::KeyPress::returnKey));
    shift_window->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    shift_window->enterModalState(true, juce::ModalCallbackFunction::create([this, clips](int r) {
        if (r != 1 || !shift_window) return;
        const auto text = shift_window->getTextEditorContents("by").trim();
        const int by = text.getIntValue();
        if (!text.containsOnly("+-0123456789") || text.isEmpty() || by < -24 || by > 24) return m.toast("A whole number from -24 to 24");
        if (auto* p = proj()) p->move_by(clips, by);
    }), false);
}
void TracksView::separate(Separating::Into into) {
    auto* p = proj();
    if (!p) return;
    if (!m.api_up) return m.toast(Api::can_start() ? "The library is still starting. Try again in a moment." : "This needs the F0Craft server, which isn't on this computer.");
    if (!separating) {
        auto& api = m.api();
        separating = std::make_unique<Separating>(*p, Server{[&api](const juce::File& f, Api::Done d) { api.upload(f, "", std::move(d), "/stems"); },
                                                             [&api](const std::string& method, const std::string& path, Api::Done d) { api.ask(method, path, nullptr, std::move(d)); }});
        separating->on_message = [this](const juce::String& s) { m.toast(s.toStdString()); };
        separating->on_change = [this] { again(); };
    }
    const auto& tr = p->edit->getTransport();
    const auto loop = tr.getLoopRange();
    for (auto* c : lanes.selected()) {
        if (!dynamic_cast<te::AudioClipBase*>(c)) continue;
        const auto r = c->getPosition().time;
        const bool stretch = tr.looping.get() && loop.getLength().inSeconds() > 0 && loop.overlaps(r);  // the loop's stretch of it
        if (const auto why = separating->add(*c, into, (stretch ? loop : r).getStart().inSeconds(), (stretch ? loop : r).getEnd().inSeconds()); why.isNotEmpty())
            m.toast(why.toStdString());
    }
}
bool TracksView::can(juce::CommandID id) const {
    if (!shown) return false;
    const auto sel = lanes.selected();
    switch (id) {
        case cmd::select_all: return std::any_of(lanes.tracks.begin(), lanes.tracks.end(), [](te::AudioTrack* t) { return t->getClips().size() > 0; });
        case cmd::clear: case cmd::remove: case cmd::duplicate: case cmd::copy: case cmd::cut: return !sel.empty();
        case cmd::paste: return Project::can_paste_clips();
        case cmd::split: {
            const auto t = te::TimePosition::fromSeconds(playhead());
            return std::any_of(sel.begin(), sel.end(), [t](te::Clip* c) { return c->getPosition().time.reduced(te::TimeDuration::fromSeconds(.001)).contains(t); });
        }
        default: return false;
    }
}
void TracksView::act(juce::CommandID id) {
    auto* p = proj();
    if (!p || !can(id)) return;
    switch (id) {
        case cmd::select_all: lanes.all(); break;
        case cmd::clear: lanes.picked.clear(); break;
        case cmd::remove: p->remove_clips(lanes.selected()), lanes.picked.clear(); break;
        case cmd::split: p->split(lanes.selected(), playhead()); break;
        case cmd::copy: Project::copy_clips(lanes.selected()); break;
        case cmd::cut: Project::copy_clips(lanes.selected()), p->remove_clips(lanes.selected()), lanes.picked.clear(); break;
        case cmd::paste: {
            const auto sel = lanes.selected();
            auto* onto = sel.empty() ? nullptr : dynamic_cast<te::AudioTrack*>(sel[0]->getTrack());
            const auto made = p->paste_clips(playhead(), onto);
            lanes.picked.assign(made.begin(), made.end());
            break;
        }
        case cmd::duplicate: {
            const auto made = p->duplicate(lanes.selected());
            lanes.picked.assign(made.begin(), made.end());
            break;
        }
        default: return;
    }
    still->repaint();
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
void TracksView::export_dialog() {
    auto* p = proj();
    if (!p || exporting) return;
    const auto tracks = Lanes::of(*p);
    auto& tr = p->edit->getTransport();
    const auto loop = tr.getLoopRange();
    double sel_from = 1e18, sel_to = 0;
    for (auto* c : lanes.selected()) {
        const auto r = c->getPosition().time;
        sel_from = std::min(sel_from, r.getStart().inSeconds()), sel_to = std::max(sel_to, r.getEnd().inSeconds());
    }
    export_window = std::make_unique<juce::AlertWindow>("Export", "", juce::MessageBoxIconType::NoIcon, this);
    export_picks.clear();
    export_box.removeAllChildren();
    int y = 0;
    for (auto* t : tracks) {
        auto& b = *export_picks.emplace_back(std::make_unique<juce::ToggleButton>(t->getName()));
        b.setToggleState(true, juce::dontSendNotification);
        b.setBounds(0, y, 320, 26), y += 26;
        export_box.addAndMakeVisible(b);
    }
    export_box.setSize(320, std::max(26, y));
    export_window->addTextBlock("Tracks");
    export_window->addCustomComponent(&export_box);
    if (m.hide > 0) {
        int below = 0;
        for (auto* t : tracks)
            for (auto* c : t->getClips())
                if (auto* mc = dynamic_cast<te::MidiClip*>(c))
                    for (auto* n : mc->getSequence().getNotes()) below += note_of(*n, 0, p->bpm).confidence < m.hide;
        if (below) export_window->addTextBlock("MusicXML and tab leave out " + juce::String(below) + (below == 1 ? " note" : " notes") + " below the hidden limit.");
    }
    export_window->addComboBox("range", {"All of it", "The loop", "The selected clips"}, "Stretch");
    auto* range = export_window->getComboBoxComponent("range");
    range->setItemEnabled(2, tr.looping.get() && loop.getLength().inSeconds() > 0);
    range->setItemEnabled(3, sel_to > sel_from);
    export_window->addComboBox("format", {"WAV", "FLAC", "MIDI", "MusicXML", "Tab, harmonica", "Tab, guitar", "Note names", "CSV", ".f0c"}, "Format");
    export_window->addComboBox("files", {"One file", "One file per track"}, "Files");
    export_window->addButton("Export", 1, juce::KeyPress(juce::KeyPress::returnKey));
    export_window->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    export_window->enterModalState(true, juce::ModalCallbackFunction::create([this, tracks, loop, sel_from, sel_to](int choice) {
        auto* p = proj();
        auto* w = export_window.get();
        if (!w || choice != 1 || !p || Lanes::of(*p) != tracks) return;
        ExportJob job;
        for (std::size_t i = 0; i < tracks.size(); ++i)
            if (export_picks[i]->getToggleState()) job.tracks.push_back(tracks[i]);
        const int range = w->getComboBoxComponent("range")->getSelectedItemIndex();
        job.from = range == 1 ? loop.getStart().inSeconds() : range == 2 ? sel_from : 0;
        job.to = range == 1 ? loop.getEnd().inSeconds() : range == 2 ? sel_to : p->edit->getLength().inSeconds();
        job.format = ExportJob::Format(w->getComboBoxComponent("format")->getSelectedItemIndex());
        job.hide = m.hide, job.key = m.key.empty() ? "C" : m.key;
        job.per_track = w->getComboBoxComponent("files")->getSelectedItemIndex() == 1;
        if (job.tracks.empty() || job.to <= job.from) return m.toast("Nothing to export");
        const auto ext = juce::String(ExportJob::extension(job.format));
        const auto start = juce::File::getSpecialLocation(juce::File::userMusicDirectory);
        if (job.per_track)
            chooser = std::make_unique<juce::FileChooser>("Export into a folder", start);
        else
            chooser = std::make_unique<juce::FileChooser>("Export as", start.getChildFile((p->folder() == juce::File() ? juce::String("Export") : p->folder().getFileName()) + ext), "*" + ext);
        const int flags = juce::FileBrowserComponent::saveMode | (job.per_track ? juce::FileBrowserComponent::canSelectDirectories : juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting);
        chooser->launchAsync(flags, [this, job, ext](const juce::FileChooser& c) mutable {
            auto f = c.getResult();
            if (f == juce::File()) return;
            job.dest = job.per_track ? f : f.withFileExtension(ext);
            if (job.per_track && !f.isDirectory() && !f.createDirectory()) return m.toast("Could not make " + f.getFullPathName().toStdString());
            export_to(std::move(job));
        });
    }), false);
}

void TracksView::export_to(ExportJob job) {
    auto* p = proj();
    if (!p || exporting) return;
    export_progress = 0;
    export_window = std::make_unique<juce::AlertWindow>("Exporting", "", juce::MessageBoxIconType::NoIcon, this);
    export_window->addProgressBarComponent(export_progress);
    export_window->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    export_window->enterModalState(true, juce::ModalCallbackFunction::create([this](int) { if (exporting) exporting->cancel(); }), false);
    exporting = std::make_unique<Exporting>(*p, std::move(job), [this](juce::String error, juce::Array<juce::File> files) {
        export_window.reset();
        juce::MessageManager::callAsync([self = juce::Component::SafePointer<TracksView>(this)] { if (self) self->exporting.reset(); });
        if (error == "Cancelled") return;
        if (error.isNotEmpty()) return m.toast("Could not export: " + error.toStdString());
        m.toast(files.size() == 1 ? "Exported " + files[0].getFullPathName().toStdString() : "Exported " + std::to_string(files.size()) + " files to " + files[0].getParentDirectory().getFullPathName().toStdString());
    });
}

void TracksView::again() { still->repaint(); }

void TracksView::frame() {
    if (exporting && export_window && export_progress != exporting->progress()) export_progress = exporting->progress(), export_window->repaint();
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
    const bool need_x = kHead + end() * lanes.line.pps > r.getWidth(), need_y = kRuler + lanes.height() > r.getHeight() - (need_x ? 10 : 0);
    bar_x.setVisible(need_x), bar_y.setVisible(need_y);
    still->setBounds(r.withTrimmedBottom(need_x ? 10 : 0).withTrimmedRight(need_y ? 10 : 0));
    const auto s = still->getBounds();
    bar_x.setBounds(s.getX() + kHead, s.getBottom(), s.getWidth() - kHead, 10), bar_y.setBounds(s.getRight(), s.getY(), 10, s.getHeight());
    header_box.setBounds(s.getX(), s.getY() + kRuler, kHead, std::max(0, s.getHeight() - kRuler));
    live->setBounds(s);
    follow_back->setBounds(s.getRight() - follow_back->wanted_width() - 14, s.getBottom() - 40, follow_back->wanted_width(), 26);
    if (fresh && shown && view_w() > kHead + 8) fresh = false, lanes.line.pps = Timeline::clamp_pps((view_w() - kHead - 8) / end());
    scroll_to(lanes.line.scroll_x, lanes.scroll_y, false);
    for (std::size_t i = 0; i < headers.size(); ++i) headers[i]->setBounds(0, lanes.offset(i) - lanes.scroll_y, kHead, lanes.row(i));
}

void TracksView::scroll_to(double x, double y, bool by_hand) {
    auto& l = lanes.line;
    const int nx = std::clamp(int(std::lround(x)), 0, l.most(end(), view_w())), ny = std::clamp(int(std::lround(y)), 0, std::max(0, lanes.height() - (lanes_h() - kRuler)));
    // Scrolled away by hand while the playhead runs: stop following, and say so.
    if (by_hand && nx != l.scroll_x && follow && shown && shown->playing()) follow_on(false);
    if (nx != l.scroll_x || ny != lanes.scroll_y) {
        const bool down = ny != lanes.scroll_y;
        l.scroll_x = nx, lanes.scroll_y = ny, again();
        if (down) for (std::size_t i = 0; i < headers.size(); ++i) headers[i]->setTopLeftPosition(0, lanes.offset(i) - ny);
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
void TracksView::practise(te::AudioTrack& t, te::MidiClip* c) {
    open(c);
    m.practise_track(&t);
}
void TracksView::open(te::MidiClip* c) {
    if (!m.practised.empty() && (!c || !c->getTrack() || c->getTrack()->itemID.toString().toStdString() != m.practised)) m.practise_track(nullptr);  // the roll of another
    opened = c;
    if (on_open) on_open();
}

}  // namespace f0craft::desk
