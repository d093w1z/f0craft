#include "arrangement.hpp"

#include "export.hpp"
#include "listedit.hpp"
#include "note_edit.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace f0craft::desk {

namespace {
constexpr const char* kKept = "Edits kept on this computer";
constexpr const char* kSnaps[] = {"Auto", "Beat", "1/8", "1/16", "Off"};

std::string new_id(const char* prefix) {
    static int next = 0;
    return std::string(prefix) + "_edit_" + juce::String::toHexString(juce::Time::currentTimeMillis()).toStdString() + "_" + std::to_string(next++);
}
std::string source_name(const std::string& s) {
    static const std::map<std::string, std::string> names = {{"chordino_nnls", "Chordino"}, {"f0craft_chroma_viterbi", "chroma templates"}, {"human_edit", "you"}, {"basic_pitch_icassp_2022", "Basic Pitch"}, {"f0craft_novelty_sections", "novelty analysis"}};
    const auto it = names.find(s);
    return it == names.end() ? s : it->second;
}
std::string fine_clock(double s) { return std::to_string(int(s) / 60) + ":" + juce::String(s - 60 * (int(s) / 60), 1).paddedLeft('0', 4).toStdString(); }
std::string percent(double c) { return std::to_string(std::lround(100 * c)) + "%"; }
std::string many(std::size_t n, const char* what) { return std::to_string(n) + " " + what; }
bool mine(const std::string& source) { return source == "human_edit"; }
double ms() { return juce::Time::getMillisecondCounterHiRes(); }

float width_of(const std::string& s, float size, bool bold) {  // measuring is slow, and the names are few
    static std::unordered_map<std::string, float> known;
    const auto key = s + (bold ? "*" : "") + std::to_string(int(size * 100));
    const auto it = known.find(key);
    return it != known.end() ? it->second : known[key] = text_width(font(size, bold), u8(s));
}
// Text from x on, cut where its box ends.
void put(juce::Graphics& g, const std::string& s, juce::Rectangle<float> box, juce::Colour c, float size = 1, bool bold = false) {
    if (box.getWidth() < 4) return;
    g.setColour(c), g.setFont(font(size, bold));
    const bool cut = width_of(s, size, bold) > box.getWidth();
    juce::Graphics::ScopedSaveState save(g);
    if (cut) g.reduceClipRegion(box.getSmallestIntegerContainer());
    g.drawText(u8(s), box.withWidth(std::max(box.getWidth(), 1000.0f)), juce::Justification::centredLeft, false);
}
void dashed(juce::Graphics& g, juce::Rectangle<float> r, float thick) {
    juce::Path p, d;
    const float dash[] = {3, 2};
    p.addRectangle(r), juce::PathStrokeType(thick).createDashedStroke(d, p, dash, 2), g.fillPath(d);
}
template <class S> const S* span_at(const std::vector<S>& list, double t) {
    for (const auto& s : list) if (t >= s.start_sec && t < s.end_sec) return &s;
    return nullptr;
}
void mark_legend(juce::Graphics& g, juce::Rectangle<float> r, const std::string& what) {
    if (what == "hit") draw_mark(g, r, Mark::hit);
    if (what == "early") draw_mark(g, r, Mark::early);
    if (what == "late") draw_mark(g, r, Mark::late);
    if (what == "missed") draw_mark(g, r, Mark::missed);
    if (what == "octave") g.setColour(colour(Token::on)), g.drawRoundedRectangle(r.reduced(1), 2, 2);
    if (what == "other") g.setColour(colour(Token::text).withAlpha(.5f)), g.fillRoundedRectangle(r, 2);
}
std::unique_ptr<Row> legend(const std::string& first, const std::vector<std::pair<std::string, std::string>>& marks) {
    auto r = std::make_unique<Row>(6, true);
    if (!first.empty()) r->make<Text>(first, Token::muted);
    for (const auto& [mark, name] : marks) {
        auto& one = r->make<Row>(6, false);
        one.make<Custom>(12, [](int) { return 14; }, [mark](juce::Graphics& g, juce::Rectangle<int> b) { mark_legend(g, b.toFloat(), mark); });
        one.make<Text>(name, Token::muted);
    }
    return r;
}
}  // namespace

void draw_mark(juce::Graphics& g, juce::Rectangle<float> r, Mark m) {  // a full bar, one raised, one dropped, an empty box
    const float part = r.getHeight() * .6f;
    g.setColour(colour(m == Mark::hit ? Token::on : m == Mark::early ? Token::early : Token::late));
    if (m == Mark::missed) return dashed(g, r.reduced(.5f), 1);
    g.fillRoundedRectangle(m == Mark::early ? r.withHeight(part) : m == Mark::late ? r.withTop(r.getBottom() - part) : r, 2);
}
std::unique_ptr<Row> marks_legend(const std::string& first) { return legend(first, {{"hit", "on time"}, {"early", "early"}, {"late", "late"}, {"missed", "missed"}}); }

// --- the roll: everything that stands still while the song plays ------------------------------------

struct Arrangement::Roll : juce::Component {
    explicit Roll(Arrangement& x) : a(x) {
        setBufferedToImage(true), setOpaque(true), setWantsKeyboardFocus(true), setRepaintsOnMouseActivity(false);
        setTitle("Arrangement timeline"), setDescription("Drag on the ruler to set a loop, click it to play from there. Plus and minus zoom, Z fits the song.");
    }
    Arrangement& a;
    struct { bool on = false; double t = 0; float x = 0; } brace;
    struct { bool on = false, moved = false; juce::Point<float> from, to; std::vector<std::string> base; } box;
    struct { bool on = false, resize = false, moved = false; std::string id, clicked, what; juce::Point<float> from; Notes origs; std::shared_ptr<const Draft> before; } drag;
    std::optional<std::pair<double, int>> ghost;  // where a double-click would add a note
    struct { bool on = false, size = false, draw = false, moved = false; int base_h = 0, v0 = 0; double t0 = 0; std::string id, what; juce::Point<float> from; Notes group; std::shared_ptr<const Draft> before; } vel;

    // --- the velocity lane: a bar at the start of each note ---
    int vel_top() const { return getHeight() - a.vel_h; }
    float vel_y(int v) const { return float(getHeight() - 4) - float(v - 1) / 126 * float(a.vel_h - 12); }
    int vel_of(float y) const { return std::clamp(int(std::lround(1 + float(getHeight() - 4 - y) / float(a.vel_h - 12) * 126)), 1, 127); }
    bool in_vel(juce::Point<float> p) const { return a.vel_h && p.y >= float(vel_top()) - 3; }
    std::shared_ptr<const umds::Note> bar_at(juce::Point<float> p) const {
        std::shared_ptr<const umds::Note> best;
        float near = 1e9f;
        for (const auto& n : a.draft->notes) {
            if (std::abs(p.x - a.X(n->start_sec)) > 4) continue;
            const float d = std::abs(p.y - vel_y(n->velocity.value_or(90)));
            if (d < near) near = d, best = n;
        }
        return best;
    }
    void vel_down(const juce::MouseEvent& e) {
        const auto p = e.position;
        vel = {};
        vel.from = p, vel.before = a.draft;
        if (p.y < float(vel_top()) + 3) { vel.on = vel.size = true, vel.base_h = a.vel_h; return; }
        if (p.x < kHead || a.locked()) return;
        vel.on = true;
        if (const auto n = bar_at(p)) {
            const bool has = std::find(a.picked.begin(), a.picked.end(), n->note_id) != a.picked.end();
            const auto ids = has ? a.picked : std::vector<std::string>{n->note_id};
            if (!has) a.choose(ids, n->note_id);
            for (const auto& x : a.draft->notes) if (std::find(ids.begin(), ids.end(), x->note_id) != ids.end()) vel.group.push_back(x);
            vel.id = n->note_id, vel.what = ids.size() > 1 ? "Change velocity of " + many(ids.size(), "notes") : "Change velocity";
        } else vel.draw = true, vel.what = "Draw velocities", vel.t0 = a.T(p.x), vel.v0 = vel_of(p.y);
        vel_drag(e);
    }
    void vel_drag(const juce::MouseEvent& e) {
        const auto p = e.position;
        if (vel.size) {
            a.vel_h = std::clamp(vel.base_h - int(p.y - vel.from.y), 40, std::max(40, getHeight() - a.top_h - 100));
            return a.resized();
        }
        const auto put_in = vel.draw ? velocity_stroke(vel.before->notes, vel.t0, vel.v0, a.T(p.x), vel_of(p.y)) : velocity_group(vel.group, vel.id, vel_of(p.y));
        auto next = *vel.before;
        for (auto& n : next.notes) {
            const auto it = put_in.find(n->note_id);
            if (it == put_in.end() || n->velocity == it->second) continue;
            auto c = *n;
            c.velocity = it->second, c.source = "human_edit", c.confidence = 1;
            n = std::make_shared<umds::Note>(std::move(c)), vel.moved = true;
        }
        a.draft = std::make_shared<Draft>(std::move(next)), a.sure = surer(a.draft->notes, a.m.hide), repaint();
    }
    void vel_up() {
        if (vel.size) return;
        if (vel.moved) { auto next = *a.draft; a.change(std::move(next), vel.what); }
        else a.draft = vel.before, a.sure = surer(a.draft->notes, a.m.hide), a.edited();
        vel.before = nullptr, vel.group.clear();
    }

    void focusGained(FocusChangeType) override { a.repaint(); }
    void focusLost(FocusChangeType) override { a.repaint(); }
    bool keyPressed(const juce::KeyPress& k) override { return a.key(k); }

    std::shared_ptr<const umds::Note> note_at(juce::Point<float> p) const {
        if (a.tab_h && p.y >= float(a.tab_top())) return nullptr;
        for (auto n = a.draft->notes.rbegin(); n != a.draft->notes.rend(); ++n)
            if (p.x >= a.X((*n)->start_sec) && p.x <= a.X((*n)->start_sec + (*n)->duration_sec) + 3 && p.y >= a.Y((*n)->pitch_midi) && p.y < a.Y((*n)->pitch_midi) + float(a.row)) return *n;
        return nullptr;
    }
    std::optional<double> loop_edge(float x) const {  // near an edge of the loop: the other one
        const auto& l = a.m.loop;
        if (l.to <= 0) return std::nullopt;
        if (std::abs(x - a.X(l.from)) < 5) return l.to;
        if (std::abs(x - a.X(l.to)) < 5) return l.from;
        return std::nullopt;
    }
    bool on_ruler(juce::Point<float> p) const { return p.y < float(kRuler + a.wave_h); }
    int pitch_at(float y) const { return a.hi - int(std::floor((y - float(a.top_h) + float(a.scroll_y)) / float(a.row))); }

    void mouseDown(const juce::MouseEvent& e) override {
        if (!a.draft) return;
        const auto p = e.position;
        if (e.mods.isPopupMenu()) return menu(p, e.mods.isAltDown());
        if (in_vel(p)) return vel_down(e);
        if (p.x < kHead) return;
        if (on_ruler(p)) {  // drag a loop (or an edge of it), click a start point
            if (a.m.drill) return;
            const auto edge = loop_edge(p.x);
            brace = {true, edge.value_or(a.snap(a.T(p.x), e.mods.isAltDown())), edge ? -1e6f : p.x};
            return;
        }
        ghost.reset();
        const bool in_sections = p.y >= float(a.sec_top) && p.y < float(a.chord_top);
        if (a.locked()) {  // practising: a click on a section loops it
            if (const auto* s = in_sections && !a.m.playing ? span_at(a.draft->sections, a.T(p.x)) : nullptr) a.m.set_loop({s->start_sec, s->end_sec});
            return;
        }
        if (a.tab_h && p.y >= float(a.tab_top())) return a.choose({});
        if (p.y >= float(a.top_h)) {
            const auto n = note_at(p);
            if (!n) return box = {true, false, p, p, e.mods.isShiftDown() ? a.picked : std::vector<std::string>{}}, void();
            const bool has = std::find(a.picked.begin(), a.picked.end(), n->note_id) != a.picked.end();
            if (e.mods.isShiftDown()) {
                auto ids = a.picked;
                if (has) std::erase(ids, n->note_id); else ids.push_back(n->note_id);
                return a.choose(ids);
            }
            auto ids = has ? a.picked : std::vector<std::string>{n->note_id};
            a.choose(ids, n->note_id);
            drag = {true, p.x > a.X(n->start_sec + n->duration_sec) - 6, false, n->note_id, n->note_id, ids.size() > 1 ? "Move " + many(ids.size(), "notes") : "Move note", p, {}, a.draft};
            for (const auto& x : a.draft->notes) if (std::find(ids.begin(), ids.end(), x->note_id) != ids.end() && (!drag.resize || x == n)) drag.origs.push_back(x);
            if (drag.resize) drag.what = "Change length";
            else if (e.mods.isAltDown()) {  // move copies, leave the notes
                auto next = *a.draft;
                ids.clear();
                for (auto& o : drag.origs) {
                    auto c = *o;
                    c.note_id = new_id("n"), c.source = "human_edit", c.confidence = 1;
                    if (o->note_id == n->note_id) drag.id = c.note_id;
                    ids.push_back(c.note_id), o = std::make_shared<umds::Note>(std::move(c)), next.notes.push_back(o);
                }
                a.draft = std::make_shared<Draft>(std::move(next)), a.choose(ids, drag.id);
                drag.what = ids.size() > 1 ? "Copy " + many(ids.size(), "notes") : "Copy note";
            }
        } else if (p.y >= float(a.chord_top)) {
            const auto* c = span_at(a.draft->chords, a.T(p.x));
            a.pick(c ? chord : none, c ? c->chord_id : "");
        } else {
            const auto* s = span_at(a.draft->sections, a.T(p.x));
            a.pick(s ? section : none, s ? s->section_id : "");
        }
    }
    void mouseDrag(const juce::MouseEvent& e) override {
        const auto p = e.position;
        if (vel.on) return vel_drag(e);
        if (brace.on) {
            if (std::abs(p.x - brace.x) < 4) return;
            const double t = a.snap(a.T(p.x), e.mods.isAltDown());
            return a.m.set_loop({std::min(brace.t, t), std::max(brace.t, t)});
        }
        if (box.on) {
            box.moved = true, box.to = p;
            const auto r = juce::Rectangle<float>(box.from, box.to);
            auto ids = box.base;
            for (const auto& n : a.draft->notes)
                if (a.X(n->start_sec + n->duration_sec) >= r.getX() && a.X(n->start_sec) <= r.getRight() && a.Y(n->pitch_midi) + float(a.row) >= r.getY() && a.Y(n->pitch_midi) <= r.getBottom()
                    && std::find(ids.begin(), ids.end(), n->note_id) == ids.end()) ids.push_back(n->note_id);
            return a.choose(ids);
        }
        if (!drag.on || drag.origs.empty()) return;
        const double dt = double(p.x - drag.from.x) / a.pps;
        const bool free = e.mods.isAltDown();
        const auto& lead = **std::find_if(drag.origs.begin(), drag.origs.end(), [&](const auto& o) { return o->note_id == drag.id; });
        std::map<std::string, std::shared_ptr<const umds::Note>> now;
        const auto put_in = [&](const umds::Note& o, double start, double length, int pitch) {
            auto n = o;
            if (pitch != o.pitch_midi) n.cents_offset = 0, n.pitch_contour.reset(), n.instrument_meta.reset();  // measured for another pitch
            n.start_sec = start, n.duration_sec = length, n.pitch_midi = pitch, n.source = "human_edit", n.confidence = 1;
            now[o.note_id] = std::make_shared<umds::Note>(std::move(n));
        };
        if (drag.resize) put_in(lead, lead.start_sec, std::max(a.grid_step(), a.snap(lead.start_sec + lead.duration_sec + dt, free) - lead.start_sec), lead.pitch_midi);
        else {
            const double shift = a.snap(lead.start_sec + dt, free && drag.what.starts_with("Move")) - lead.start_sec;
            const int up = -int(std::lround((p.y - drag.from.y) / float(a.row)));
            if (shift == 0 && up == 0 && !drag.moved) return;
            for (const auto& o : drag.origs) put_in(*o, std::max(0.0, o->start_sec + shift), o->duration_sec, std::clamp(o->pitch_midi + up, 0, 127));
        }
        drag.moved = true;
        auto next = *a.draft;
        for (auto& n : next.notes) if (const auto it = now.find(n->note_id); it != now.end()) n = it->second;
        a.draft = std::make_shared<Draft>(std::move(next)), a.sure = surer(a.draft->notes, a.m.hide), repaint();
    }
    void mouseUp(const juce::MouseEvent& e) override {
        if (std::exchange(vel.on, false)) return vel_up();
        if (std::exchange(brace.on, false)) { if (std::abs(e.position.x - brace.x) < 4) a.m.set_loop({brace.t, 0}); return; }  // a click: play from here
        if (std::exchange(box.on, false)) { if (!box.moved) a.choose(box.base); return repaint(); }
        if (!std::exchange(drag.on, false)) return;
        const auto now = [&]() -> const umds::Note* { for (const auto& n : a.draft->notes) if (n->note_id == drag.id) return n.get(); return nullptr; }();
        const auto lead = std::find_if(drag.origs.begin(), drag.origs.end(), [&](const auto& o) { return o->note_id == drag.id; });
        if (now && lead != drag.origs.end() && (now->start_sec != (*lead)->start_sec || now->pitch_midi != (*lead)->pitch_midi || now->duration_sec != (*lead)->duration_sec)) {
            auto next = *a.draft;
            a.change(std::move(next), drag.what);
        } else {  // a plain click: the notes as they were, unmoved copies dropped, one note selected
            a.draft = drag.before, a.choose({drag.clicked}), a.edited();
        }
        drag.origs.clear(), drag.before = nullptr;
    }
    void mouseMove(const juce::MouseEvent& e) override {
        if (!a.draft) return;
        const auto p = e.position;
        if (in_vel(p)) {
            if (ghost) ghost.reset(), repaint();
            return setMouseCursor(p.y < float(vel_top()) + 3 ? juce::MouseCursor::UpDownResizeCursor : juce::MouseCursor::NormalCursor);
        }
        const bool roll = p.x > kHead && p.y >= float(a.top_h);
        const auto over = roll && !a.locked() ? note_at(p) : nullptr;
        using C = juce::MouseCursor;
        C c = C::NormalCursor;
        if (p.x > kHead && on_ruler(p)) c = loop_edge(p.x) ? C::LeftRightResizeCursor : C::IBeamCursor;
        else if (a.locked()) { if (p.x > kHead && p.y >= float(a.sec_top) && p.y < float(a.chord_top) && span_at(a.draft->sections, a.T(p.x))) c = C::PointingHandCursor; }
        else if (over) c = p.x > a.X(over->start_sec + over->duration_sec) - 6 ? C::LeftRightResizeCursor : e.mods.isAltDown() ? C::CopyingCursor : C::DraggingHandCursor;
        setMouseCursor(c);
        std::optional<std::pair<double, int>> g;
        if (!a.locked() && roll && !over && !(a.tab_h && p.y >= float(a.tab_top())))
            if (const int q = pitch_at(p.y); q >= a.lo && q <= a.hi) g.emplace(a.snap(a.T(p.x), e.mods.isAltDown()), q);
        if (g != ghost) ghost = g, repaint();
    }
    void mouseExit(const juce::MouseEvent&) override { if (ghost) ghost.reset(), repaint(); }
    void mouseDoubleClick(const juce::MouseEvent& e) override {
        const auto p = e.position;
        if (!a.draft || a.locked() || p.x < kHead || on_ruler(p) || in_vel(p) || (a.tab_h && p.y >= float(a.tab_top()))) return;
        const double t = a.snap(a.T(p.x), e.mods.isAltDown());
        auto next = *a.draft;
        const auto by_start = [](const auto& x, const auto& y) { return x.start_sec < y.start_sec; };
        if (p.y >= float(a.top_h)) {
            const int q = pitch_at(p.y);
            if (note_at(p) || q < a.lo || q > a.hi) return;
            umds::Note n;
            n.note_id = new_id("n"), n.pitch_midi = q, n.start_sec = t, n.duration_sec = a.beat_len > 0 ? a.beat_len : .5, n.velocity = 90, n.source = "human_edit";
            const auto id = n.note_id;
            next.notes.push_back(std::make_shared<umds::Note>(std::move(n)));
            a.change(std::move(next), "Add note"), a.choose({id});
        } else if (p.y >= float(a.chord_top)) {
            if (span_at(next.chords, a.T(p.x))) return;
            umds::Chord c;
            c.symbol = "C", c.end_sec = a.end();
            for (const auto& x : next.chords) if (x.start_sec < t) c.symbol = x.symbol; else { c.end_sec = x.start_sec; break; }
            const auto parsed = parse_chord(c.symbol).value_or(Parsed{"C", "maj", {}});
            c.chord_id = new_id("ch"), c.root = parsed.root, c.quality = parsed.quality, c.bass = parsed.bass, c.start_sec = t, c.end_sec = std::min(c.end_sec, t + (a.beat_len > 0 ? 4 * a.beat_len : 2));
            c.confidence = 1, c.source = "human_edit";
            const auto id = c.chord_id;
            next.chords.push_back(std::move(c)), std::stable_sort(next.chords.begin(), next.chords.end(), by_start);
            a.change(std::move(next), "Add chord"), a.pick(chord, id);
        } else {
            if (span_at(next.sections, a.T(p.x))) return;
            umds::Section s{new_id("s"), "New section", t, a.end(), 1, "human_edit"};
            for (const auto& x : next.sections) if (x.start_sec > t) { s.end_sec = x.start_sec; break; }
            const auto id = s.section_id;
            next.sections.push_back(std::move(s)), std::stable_sort(next.sections.begin(), next.sections.end(), by_start);
            a.change(std::move(next), "Add section"), a.pick(section, id);
        }
    }
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override {
        if (e.mods.isCtrlDown() || e.mods.isCommandDown()) return a.zoom(w.deltaY > 0 ? 1.25 : 0.8, e.position.x);
        const double step = 300;
        if (e.mods.isShiftDown()) a.scroll_to(a.scroll_x - (w.deltaY + w.deltaX) * step, a.scroll_y, true);
        else a.scroll_to(a.scroll_x - w.deltaX * step, a.scroll_y - w.deltaY * step, true);
    }

    void menu(juce::Point<float> p, bool free) {
        auto& m = a.m;
        const double t = p.x < kHead ? m.loop.from : std::max(0.0, a.snap(a.T(p.x), free));
        const auto n = p.x >= kHead && p.y >= float(a.top_h) ? note_at(p) : nullptr;
        const auto* sp = p.x >= kHead && p.y >= float(a.sec_top) && p.y < float(a.chord_top) ? span_at(a.draft->sections, a.T(p.x)) : nullptr;
        const auto s = sp ? std::optional(*sp) : std::nullopt;
        std::vector<Command> c;
        if (n && !m.drill) {
            if (a.locked()) c = {{"Correct this note", "", [this, id = n->note_id] { a.m.set_edit(true), a.choose({id}); }, m.playing}, {}};
            else {
                if (std::find(a.picked.begin(), a.picked.end(), n->note_id) == a.picked.end()) a.choose({n->note_id});
                const std::set<std::string> ids(a.picked.begin(), a.picked.end());
                const auto these = ids.size() > 1 ? many(ids.size(), "notes") : "note";
                c = {{"Duplicate " + these, "", [this, ids, these] { twice(ids, "Duplicate " + these); }},
                     {"An octave higher", "Shift+↑", [this, ids] { a.edit_notes(ids, "Octave up", [](umds::Note& x) { x.pitch_midi = std::min(127, x.pitch_midi + 12); }); }},
                     {"An octave lower", "Shift+↓", [this, ids] { a.edit_notes(ids, "Octave down", [](umds::Note& x) { x.pitch_midi = std::max(0, x.pitch_midi - 12); }); }},
                     {"Start on the grid", "", [this, ids, these] { a.edit_notes(ids, "Quantize " + these, [this](umds::Note& x) { x.start_sec = a.snap(x.start_sec); }); }},
                     {"Remove " + these, keys_of(cmd::remove),[this] { a.remove_selected(); }},
                     {}};
            }
        }
        if (!m.drill) {
            c.push_back({"Play from here", "", [this, at = n ? n->start_sec : t] { a.m.set_loop({at, 0}), a.m.play(Loop{at, 0}); }, m.playing || !m.blocked().empty()});
            if (s) c.push_back({"Loop “" + s->label + "”", "", [this, s] { a.m.set_loop({s->start_sec, s->end_sec}); }, m.playing});
            if (m.loop.to > 0) c.push_back({"Clear the loop", "", [this] { a.m.set_loop({}); }, m.playing});
            c.push_back({});
        }
        if (!m.drill && !a.clip) {  // of the library's part
            if (s) c.push_back({"Export “" + s->label + "” as MIDI", "", [this, s] { a.m.export_midi("The stretch", a.m.track_id, s->start_sec, s->end_sec); }, a.dirty()});
            c.push_back({m.loop.to > 0 ? std::string("Export the loop as MIDI") + (a.dirty() ? " (save first)" : "") : "Export as MIDI: drag on the ruler first", "",
                         [this] { a.m.export_midi("The stretch", a.m.track_id, a.m.loop.from, a.m.loop.to); }, m.loop.to <= 0 || a.dirty()});
            c.push_back({});
        }
        c.push_back({"Fit the whole song", "Z", [this] { a.fit(); }});
        if (!m.drill && !a.clip) c.push_back({a.locked() ? "Edit this part" : "Back to practising", "E", [this] { a.m.set_edit(!a.m.edit); }, m.playing});
        open_menu(c);
    }
    void twice(const std::set<std::string>& ids, const std::string& what) {  // right behind themselves, on the grid
        double from = 1e9, to = 0;
        for (const auto& n : a.draft->notes) if (ids.contains(n->note_id)) from = std::min(from, n->start_sec), to = std::max(to, n->start_sec + n->duration_sec);
        const double by = std::max(a.grid_step(), a.snap(to) - from);
        auto next = *a.draft;
        std::vector<std::string> more;
        for (const auto& n : a.draft->notes) {
            if (!ids.contains(n->note_id)) continue;
            auto c = *n;
            c.note_id = new_id("n"), c.start_sec += by, c.source = "human_edit", c.confidence = 1, more.push_back(c.note_id);
            next.notes.push_back(std::make_shared<umds::Note>(std::move(c)));
        }
        a.change(std::move(next), what), a.choose(more);
    }

    void paint(juce::Graphics& g) override {
        const auto began = ms();
        draw(g);
        const double took = ms() - began;
        a.paint_ms += took, a.worst_ms = std::max(a.worst_ms, took), ++a.paints;
    }

    void grid(juce::Graphics& g, float top, float bottom) { draw_grid(g, a.line(), getWidth(), top, bottom); }

    void draw(juce::Graphics& g) {
        const int w = getWidth(), h = getHeight();
        g.fillAll(colour(Token::lane));
        if (!a.draft) return;
        const auto hue = part_swatch(a.part->instrument, a.part->id);
        const auto note_colour = part_colour(hue), tint = part_colour(hue, true);
        const float R = float(a.row);
        const double t0 = a.T(kHead), t1 = a.T(w);
        const auto seen = [&](double from, double to) { return to >= t0 && from <= t1; };
        const auto* marks = a.m.marks();
        const auto mark_of = [&](const std::string& id) -> std::optional<Mark> {
            if (!marks) return std::nullopt;
            const auto it = marks->find(id);
            return it == marks->end() ? std::nullopt : std::optional(it->second);
        };
        const float size = std::min(15.0f, R - 2) / kRem;
        {
            juce::Graphics::ScopedSaveState save(g);
            g.reduceClipRegion(kHead, a.top_h, w - kHead, h - a.vel_h - a.top_h);
            for (int p = a.lo; p <= a.hi; ++p) {
                if (black_key(p)) g.setColour(colour(Token::row_black)), g.fillRect(float(kHead), a.Y(p), float(w - kHead), R);
                if (p % 12 == 0) g.setColour(colour(Token::grid_beat)), g.fillRect(float(kHead), a.Y(p) + R - 1, float(w - kHead), 1.0f);
            }
            grid(g, float(a.top_h), float(h));
            std::unordered_map<int, std::string> names;
            g.setColour(note_colour.withMultipliedAlpha(.15f));
            for (const auto& np : a.faint) {  // the track's other clips
                const auto& n = *np;
                if (n.start_sec > t1) break;
                if (!seen(n.start_sec, n.start_sec + n.duration_sec)) continue;
                const float ww = std::max(4.0f, float(n.duration_sec * a.pps) - 1);
                g.fillRoundedRectangle(a.X(n.start_sec), a.Y(n.pitch_midi) + 1, ww, R - 2, std::min(3.0f, ww / 2));
            }
            for (const auto& np : a.locked() ? a.sure : a.draft->notes) {
                const auto& n = *np;
                if (n.start_sec > t1 && !drag.on) break;
                if (!seen(n.start_sec, n.start_sec + n.duration_sec)) continue;
                const float y = a.Y(n.pitch_midi);
                if (y < float(a.top_h) - R || y > float(h)) continue;
                const bool edited = mine(n.source), hidden = a.m.hide > 0 && !edited && n.confidence < a.m.hide;  // faint while editing
                const float x0 = a.X(n.start_sec), ww = std::max(4.0f, float(n.duration_sec * a.pps) - 1);
                const auto mark = mark_of(n.note_id);
                // Paler where the analysis was less sure. Your own notes are solid, with a pale line along the top.
                const float alpha = hidden ? .15f : mark == Mark::missed ? .3f : edited ? 1 : .4f + .6f * float(n.confidence);
                const float soft = n.velocity ? .85f + .15f * float(*n.velocity) / 127 : 1;  // a harder note a little stronger
                g.setColour(note_colour.withMultipliedAlpha(alpha * soft)), g.fillRoundedRectangle(x0, y + 1, ww, R - 2, std::min(3.0f, ww / 2));
                if (edited) g.setColour(tint.withMultipliedAlpha(alpha)), g.fillRect(x0 + 1, y + 1, std::max(2.0f, ww - 2), 2.0f);
                if (mark == Mark::missed) g.setColour(colour(Token::late)), dashed(g, {x0 + .5f, y + 1.5f, ww - 1, R - 3}, 1.5f);
                else if (mark == Mark::early) g.setColour(colour(Token::early)), g.fillRect(x0 - 3, y + 2, 3.0f, R - 4);
                else if (mark == Mark::late) g.setColour(colour(Token::late)), g.fillRect(x0 + ww, y + 2, 3.0f, R - 4);
                if (n.note_id == a.sel_id || std::find(a.picked.begin(), a.picked.end(), n.note_id) != a.picked.end()) g.setColour(colour(Token::select)), g.drawRect(juce::Rectangle<float>(x0 - 1, y, ww + 2, R), 2);
                if (hidden || ww < 12) continue;
                auto it = names.find(n.pitch_midi);
                if (it == names.end()) it = names.emplace(n.pitch_midi, a.name_of(n.pitch_midi)).first;
                if (width_of(it->second, size, true) + 8 <= ww) {
                    const float from = std::max(x0 + 4, float(kHead) + 4);
                    put(g, it->second, {from, y, x0 + ww - from, R}, colour(Token::app), size, true);
                }
            }
            if (ghost && a.beat_sec > 0) g.setColour(colour(Token::select)), dashed(g, {a.X(ghost->first) + .5f, a.Y(ghost->second) + 1.5f, std::max(4.0f, float(a.beat_sec * a.pps) - 1), R - 3}, 1);
            if (box.on && box.moved) {
                const auto r = juce::Rectangle<float>(box.from, box.to);
                g.setColour(colour(Token::select_soft)), g.fillRect(r), g.setColour(colour(Token::select)), g.drawRect(r, 1);
            }
            if (a.tab_h) tablature(g, t0, t1);
        }

        // The lanes that stay on top: ruler, recording, sections, chords.
        g.setColour(colour(Token::panel)), g.fillRect(kHead, 0, w - kHead, a.top_h);
        {
            juce::Graphics::ScopedSaveState save(g);
            g.reduceClipRegion(kHead, 0, w - kHead, h);
            grid(g, kRuler, float(a.top_h));
            if (a.wave_h) {
                const auto& pk = a.m.peaks;
                const float mid = kRuler + kWave / 2.0f;
                juce::RectangleList<float> bars;
                for (int x = kHead; x < w; ++x) {
                    const long from = std::max(0L, long(std::floor(a.T(x) * pk.per_sec))), to = std::max(from + 1, long(std::floor(a.T(x + 1) * pk.per_sec)));
                    float v = 0;
                    for (long i = from; i < to && i < long(pk.peaks.size()); ++i) v = std::max(v, pk.peaks[std::size_t(i)]);
                    const float hh = std::max(1.0f, v * (kWave - 10));
                    bars.addWithoutMerging({float(x), mid - hh / 2, 1, hh});
                }
                g.setColour(colour(Token::wave)), g.fillRectList(bars);
            }
            if (a.lanes) lanes(g, seen, mark_of);
            draw_ruler(g, a.line(), w, kRuler);
            loop(g);
        }
        g.setColour(colour(Token::border)), g.fillRect(kHead, a.top_h - 1, w - kHead, 1);
        headers(g, note_colour);
        velocities(g, t0, t1, note_colour);
    }

    void velocities(juce::Graphics& g, double t0, double t1, juce::Colour note_colour) {
        if (!a.vel_h) return;
        const int w = getWidth(), top = vel_top();
        g.setColour(colour(Token::panel)), g.fillRect(kHead, top, w - kHead, a.vel_h);
        g.setColour(colour(Token::raised)), g.fillRect(0, top, kHead, a.vel_h);
        g.setColour(colour(Token::border)), g.fillRect(0, top, w, 1);
        g.setColour(colour(Token::border_strong)), g.fillRoundedRectangle(float(w) / 2 - 12, float(top) + 1, 24, 3, 1.5f);
        put(g, "Velocity", {10, float(top) + 6, kHead - 14, 16}, colour(Token::text), 1, true);
        put(g, "hollow: not set", {10, float(top) + 22, kHead - 14, 16}, colour(Token::muted), 11 / kRem);
        juce::Graphics::ScopedSaveState save(g);
        g.reduceClipRegion(kHead, top + 1, w - kHead, a.vel_h - 1);
        const float bottom = float(h_end());
        for (const auto& np : a.locked() ? a.sure : a.draft->notes) {
            const auto& n = *np;
            if (n.start_sec > t1) break;
            if (n.start_sec < t0 - 1) continue;
            const float y = vel_y(n.velocity.value_or(90));
            const juce::Rectangle<float> bar(a.X(n.start_sec) - 2, y, 5, bottom - y);
            const bool chosen = n.note_id == a.sel_id || std::find(a.picked.begin(), a.picked.end(), n.note_id) != a.picked.end();
            if (n.velocity) g.setColour(note_colour.withMultipliedAlpha(chosen ? 1.0f : .7f)), g.fillRect(bar);
            else g.setColour(note_colour.withMultipliedAlpha(.7f)), g.drawRect(bar, 1.0f);
            if (chosen) g.setColour(colour(Token::select)), g.fillRect(bar.withHeight(2));
        }
    }
    int h_end() const { return getHeight() - 4; }

    template <class S, class M> void lanes(juce::Graphics& g, S seen, M mark_of) {
        const auto name = [&](const std::string& s, double from, double to, int top, int tall, bool bold) {
            const float x = std::max(a.X(from), float(kHead)) + 6;
            put(g, s, {x, float(top), a.X(to) - x, float(tall)}, colour(Token::text), 1, bold);
        };
        bool odd = false;
        for (const auto& s : a.draft->sections) {
            odd = !odd;
            if (!seen(s.start_sec, s.end_sec)) continue;
            const auto r = juce::Rectangle<float>(a.X(s.start_sec) + 1, float(a.sec_top) + 3, std::max(2.0f, a.X(s.end_sec) - a.X(s.start_sec) - 2), kSections - 6);
            g.setColour(colour(odd ? Token::border : Token::raised)), g.fillRoundedRectangle(r, 3);
            if (a.sel_kind == section && a.sel_id == s.section_id) g.setColour(colour(Token::select)), g.drawRect(r.expanded(1), 2);
            name(s.label.empty() ? "section" : s.label, s.start_sec, s.end_sec, a.sec_top, kSections, false);
        }
        for (const auto& c : a.draft->chords) {
            if (!seen(c.start_sec, c.end_sec)) continue;
            const bool edited = mine(c.source);
            const auto mark = mark_of(c.chord_id);  // a chord take's report
            const auto r = juce::Rectangle<float>(a.X(c.start_sec) + 1, float(a.chord_top) + 3, std::max(2.0f, a.X(c.end_sec) - a.X(c.start_sec) - 2), kChords - 6);
            g.setColour(colour(Token::border_strong).withMultipliedAlpha(mark == Mark::missed ? .3f : edited ? 1 : .3f + .7f * float(c.confidence))), g.fillRoundedRectangle(r, 3);
            if (mark == Mark::missed) g.setColour(colour(Token::late)), dashed(g, r.reduced(.5f), 1.5f);
            else if (mark == Mark::early || mark == Mark::late) g.setColour(colour(mark == Mark::early ? Token::early : Token::late)), g.fillRect(r.withWidth(3));
            if (edited) g.setColour(colour(Token::text)), g.fillRect(r.reduced(1, 0).withHeight(2));
            if (a.sel_kind == chord && a.sel_id == c.chord_id) g.setColour(colour(Token::select)), g.drawRect(r.expanded(1), 2);
            name(c.symbol, c.start_sec, c.end_sec, a.chord_top, kChords, true);
        }
    }
    void tablature(juce::Graphics& g, double t0, double t1) {
        const int w = getWidth(), top = a.tab_top();
        g.setColour(colour(Token::panel)), g.fillRect(kHead, top, w - kHead, a.tab_h), g.setColour(colour(Token::border)), g.fillRect(kHead, top, w - kHead, 1);
        const float gap = float(a.tab_h - 16) / 5;
        const bool harp = a.m.kind == "harmonica";
        if (!harp) for (int s = 0; s < 6; ++s) g.fillRect(float(kHead), float(top) + 8 + float(s) * gap, float(w - kHead), 1.0f);
        for (const auto& n : a.sure) {
            if (n->start_sec > t1) break;
            if (n->start_sec < t0) continue;
            const float x = a.X(n->start_sec);
            if (harp) {
                const auto t = harp_tab(n->pitch_midi, a.m.key, a.m.layout);
                put(g, t.value_or("×"), {x, float(top), 60, float(a.tab_h)}, colour(t ? Token::text : Token::error), 13 / kRem, true);
            } else if (const auto at = guitar_spot(n->pitch_midi)) {
                const auto r = juce::Rectangle<float>(x - 2, float(top) + 2 + float(at->first - 1) * gap, 14, 12);
                g.setColour(colour(Token::panel)), g.fillRect(r);
                g.setColour(colour(Token::text)), g.setFont(font(11 / kRem, true)), g.drawText(juce::String(at->second), r, juce::Justification::centred, false);
            }
        }
    }
    void loop(juce::Graphics& g) {  // the brace, across every lane
        const auto& l = a.m.loop;
        if (a.m.drill || (l.from <= 0 && l.to <= 0)) return;
        draw_loop(g, a.line(), l.from, l.to, float(kRuler), float(getHeight()));
    }
    void headers(juce::Graphics& g, juce::Colour note_colour) {
        const int h = getHeight();
        g.setColour(colour(Token::raised)), g.fillRect(0, 0, kHead, h);
        const auto header = [&](int y, int tall, const std::string& name, const std::string& sub = {}) {
            g.setColour(colour(Token::border)), g.fillRect(0, y + tall - 1, kHead, 1);
            const float mid = float(y) + float(tall) / 2;
            if (sub.empty()) return put(g, name, {10, float(y), kHead - 14, float(tall)}, colour(Token::text), 1, true);
            put(g, name, {10, mid - 15, kHead - 14, 16}, colour(Token::text), 1, true);
            put(g, sub, {10, mid, kHead - 14, 16}, colour(Token::muted), 11 / kRem);
        };
        header(0, kRuler, !a.lane_beats().empty() || a.beat_len > 0 ? "Bar" : "Seconds");
        if (a.wave_h) header(kRuler, kWave, "Recording", "the song as heard");
        if (a.lanes) {
            header(a.sec_top, kSections, "Sections");
            std::string from = a.draft->chords.empty() ? "" : "yours";
            for (const auto& c : a.draft->chords) if (!mine(c.source)) { from = source_name(c.source); break; }
            header(a.chord_top, kChords, "Chords", from);
        }
        juce::Graphics::ScopedSaveState save(g);
        g.reduceClipRegion(0, a.top_h, kHead, h - a.top_h);
        const float R = float(a.row), size = std::min(12.0f, R - 4) / kRem;
        for (int p = a.lo; p <= a.hi; ++p) {
            const bool black = black_key(p);
            const auto r = juce::Rectangle<float>(kHead - kKeys, a.Y(p), kKeys, R - (black ? 0 : 1));
            g.setColour(colour(black ? Token::key_black : Token::key_white)), g.fillRect(r);
            const auto name = a.tab_h && a.tab_names ? a.tab_of(p) : p % 12 == 0 ? note_name(p) : "";
            if (!name.empty()) put(g, name, r.withTrimmedLeft(3), colour(black ? Token::text : Token::app), size);
        }
        const int rows = (a.hi - a.lo + 1) * a.row;
        g.setColour(colour(Token::raised)), g.fillRect(0, a.top_h, kHead - kKeys, std::max(rows, h));
        g.setColour(note_colour), g.fillRect(0, a.top_h, 4, std::min(rows - a.scroll_y, h));
        auto name = a.m.drill ? text(*a.m.drill, "title") : a.part_label();
        juce::AttributedString s;
        s.append(u8(name), font(1, true), colour(Token::text)), s.setWordWrap(juce::AttributedString::byWord);
        juce::TextLayout l;
        l.createLayout(s, kHead - kKeys - 14.0f);
        l.draw(g, {10, float(a.top_h) + 7, kHead - kKeys - 14, 48});
        put(g, a.m.drill ? "drill, read only" : a.part->provenance == "human_verified" ? "checked by you" : "not checked yet", {10, float(a.top_h) + 10 + std::min(48.0f, l.getHeight()), kHead - kKeys - 14, 16}, colour(Token::muted), 11 / kRem);
        if (a.tab_h) {
            g.setColour(colour(Token::raised)), g.fillRect(0, a.tab_top(), kHead, a.tab_h), g.setColour(colour(Token::border)), g.fillRect(0, a.tab_top(), kHead, 1);
            const bool harp = a.m.kind == "harmonica";
            header(a.tab_top(), a.tab_h, harp ? "Harmonica tab" : "Guitar tab", harp ? a.m.key + " harp" : "standard tuning");
        }
        g.setColour(colour(Token::border)), g.fillRect(kHead - 1, 0, 1, h);
    }
};

// --- what is being played, over the roll ------------------------------------------------------------
// The notes heard now are named beside their row and lit on the keys, also while nothing plays. During a song
// they leave a trail: gold over a note that was right, outlined gold in another octave, pale for any other.

struct Arrangement::Live : juce::Component {
    explicit Live(Arrangement& x) : a(x) { setInterceptsMouseClicks(false, false); }
    Arrangement& a;
    void paint(juce::Graphics& g) override {
        if (!a.draft || !a.m.now) return;
        const auto& t = *a.m.now;
        const float w = float(getWidth()), h = float(getHeight()), R = float(a.row);
        const auto gold = colour(Token::on), pale = colour(Token::text), dark = colour(Token::app);
        auto j = t.jam_now();
        if (j && (j->kind == "drill") != a.m.drill.has_value()) j.reset();
        const bool running = j && j->elapsed >= 0;
        const double at = j ? j->song_time() : 0;
        const float line = j ? a.X(at) : 0;
        const auto pill = [&](const std::string& s, float y, bool good) {
            const float ww = width_of(s, 1.5f, true) + 16;
            const float x = !j || line < kHead ? kHead + 8 : std::min(line - ww - 8 >= kHead ? line - ww - 8 : line + 8, w - ww - 4);
            const juce::Rectangle<float> r(x, y - 14, ww, 28);
            g.setColour(good ? gold : dark), g.fillRoundedRectangle(r, 5), g.setColour(good ? dark : pale), g.drawRoundedRectangle(r, 5, 2);
            g.setFont(font(1.5f, true)), g.setColour(good ? dark : pale), g.drawText(u8(s), r, juce::Justification::centred, false);
        };
        if (a.m.kind == "chords") {
            if (t.chord && a.lanes) {
                const auto* due = running ? span_at(a.draft->chords, at) : nullptr;
                const bool good = due && chord_tones(due->root, due->quality) == chord_tones(t.chord->root, t.chord->quality);
                pill(pretty_chord(t.chord->symbol) + (good ? " ✓" : due ? ", not " + pretty_chord(due->symbol) : ""), float(a.chord_top) + kChords / 2.0f, good);
            }
        } else {
            const float top = float(a.top_h), bottom = std::min(h, float(a.tab_top()));
            std::set<int, std::greater<>> now;
            for (const double m : a.last_heard) now.insert(int(std::lround(m)));
            {
                juce::Graphics::ScopedSaveState save(g);
                g.reduceClipRegion(juce::Rectangle<float>(0, top, w, bottom - top).toNearestInt());
                for (const int p : now) {
                    g.setColour(gold.withAlpha(.18f)), g.fillRect(float(kHead), a.Y(p), w - kHead, R);
                    if (p >= a.lo && p <= a.hi) g.setColour(gold), g.fillRect(float(kHead - kKeys), a.Y(p), float(kKeys), R - 1);
                }
                g.reduceClipRegion(kHead, int(top), int(w) - kHead, int(bottom - top));
                const auto bar = [&](int p, const Band& b) {
                    const float x = a.X(b.from), ww = std::max(3.0f, float((b.to - b.from) * a.pps));
                    if (x > w || x + ww < kHead) return;
                    const juce::Rectangle<float> r(x, a.Y(p) + 1, ww, R - 2);
                    if (b.right == Right::yes) g.setColour(gold), g.fillRoundedRectangle(r, 3), g.setColour(pale), g.drawRoundedRectangle(r, 3, 1.5f);
                    else if (b.right == Right::octave) g.setColour(gold), g.drawRoundedRectangle(r, 3, 2);
                    else g.setColour(pale.withAlpha(.5f)), g.fillRoundedRectangle(r, 3);
                };
                for (const auto& b : a.trail.bands) {
                    bar(b.p, b);
                    if (b.right == Right::octave) for (const int p : due_at(a.sure, b.from)) if ((p - b.p) % 12 == 0) bar(p, b);  // and on the note it was meant for
                }
                juce::Path sung;
                double last = -1e9;
                for (const auto& [s, m] : a.trail.line) {
                    const float x = a.X(s), y = a.Y(m) + R / 2;
                    if (x >= kHead - 20 && x <= w) { if (s - last < .06 && !sung.isEmpty()) sung.lineTo(x, y); else sung.startNewSubPath(x, y); }
                    last = s;
                }
                g.setColour(pale), g.strokePath(sung, juce::PathStrokeType(1.5f, juce::PathStrokeType::curved));
            }
            const auto due = running ? due_at(a.sure, a.trail.t > -1e8 ? a.trail.t : at) : std::vector<int>{};
            float free = -1e9f;  // of several notes, one name under the other
            for (const int p : now) {
                const float y = a.Y(p) + R / 2, kept = std::max(std::clamp(y, top + 16, std::max(top + 16, bottom - 16)), free);
                free = kept + 30;
                pill(advice(p, due, [&](int x) { return a.name_of(x); }) + (y < top ? " (above what is shown)" : y > bottom ? " (below what is shown)" : ""), kept, judge(p, due) == Right::yes);
            }
        }
        if (j && line >= kHead && line <= w) g.setColour(dark), g.fillRect(line - 2, 0.0f, 4.0f, h), g.setColour(colour(Token::playhead)), g.fillRect(line - 1, 0.0f, 2.0f, h);
    }
};

// --- the whole ----------------------------------------------------------------------------------------

// The notes as rows: time, length and the hole, fret or name, each typed over, and a row deleted. Through the
// roll's own edits, so the two always agree.
struct Arrangement::List : juce::Component, juce::TableListBoxModel {
    enum Col { time = 1, length, tab, gone };
    struct Cell : juce::Label {
        int row = 0, col = 0;
        explicit Cell(List& l) {
            setColour(textColourId, colour(Token::text)), setFont(desk::font(.9f));
            onTextChange = [this, &l] { l.typed(row, col, getText().toStdString()); };
        }
    };
    struct Del : Button {
        int row = 0;
        explicit Del(List& l) : Button("Delete", [this, &l] { l.later([id = l.id(row)](Arrangement& a) { const auto s = list_remove(*a.draft, id); if (s.ok) a.change(s.next, s.what); }); }) {}
    };

    Arrangement& a;
    juce::TableListBox table{"Notes", this};
    explicit List(Arrangement& x) : a(x) {
        auto& h = table.getHeader();
        const int flags = juce::TableHeaderComponent::visible | juce::TableHeaderComponent::resizable;
        h.addColumn("Time (s)", time, 110, 60, -1, flags), h.addColumn("Length (s)", length, 110, 60, -1, flags);
        h.addColumn("Note", tab, 130, 60, -1, flags), h.addColumn("", gone, 90, 60, -1, flags);
        table.setRowHeight(28), table.setColour(juce::ListBox::backgroundColourId, colour(Token::panel));
        addAndMakeVisible(table);
    }
    void resized() override { table.setBounds(getLocalBounds()); }
    void update() {
        table.getHeader().setColumnName(tab, a.m.kind == "harmonica" ? "Hole" : a.m.kind == "guitar" ? "String:fret" : "Note");
        table.updateContent(), table.repaint();
    }
    std::string id(int row) const { return a.draft && row < int(a.draft->notes.size()) ? a.draft->notes[std::size_t(row)]->note_id : ""; }
    // After the click or the typing is over: the change can delete the cell it came from.
    void later(std::function<void(Arrangement&)> f) {
        juce::MessageManager::callAsync([self = SafePointer<Arrangement>(&a), f = std::move(f)] { if (self && self->draft && !self->locked()) f(*self); });
    }
    void typed(int row, int col, const std::string& text) {
        later([id = id(row), col, text](Arrangement& a) {
            ListStep s;
            if (col == tab) s = list_retype(*a.draft, id, a.m.kind, a.m.key.empty() ? "C" : a.m.key, text, a.m.layout);
            else {
                char* e = nullptr;
                const double v = std::strtod(text.c_str(), &e);
                while (e && (*e == ' ' || *e == 's')) ++e;
                s = e == text.c_str() || *e ? ListStep{false, "Type a length in seconds, like 0.5.", {}, {}} : list_length(*a.draft, id, v);
            }
            if (s.ok) return a.change(s.next, s.what);
            if (!s.why.empty()) a.m.toast(s.why);
            if (a.list) a.list->update();
        });
    }
    std::string text(int row, int col) const {
        if (!a.draft || row >= int(a.draft->notes.size())) return {};
        const auto& n = *a.draft->notes[std::size_t(row)];
        if (col == time) return fixed(n.start_sec, 3);
        if (col == length) return fixed(n.duration_sec, 3);
        return cell_of(n.pitch_midi, a.m.kind, a.m.key.empty() ? "C" : a.m.key, a.m.layout);
    }

    int getNumRows() override { return a.draft ? int(a.draft->notes.size()) : 0; }
    void paintRowBackground(juce::Graphics& g, int row, int, int, bool selected) override {
        if (selected) g.fillAll(colour(Token::raised));
        else if (row % 2) g.fillAll(colour(Token::panel).brighter(.04f));
    }
    void paintCell(juce::Graphics& g, int row, int col, int w, int h, bool) override {
        if (col != time) return;
        g.setColour(colour(Token::muted)), g.setFont(font(.9f));
        g.drawText(u8(text(row, col)), 6, 0, w - 12, h, juce::Justification::centredLeft);
    }
    juce::Component* refreshComponentForCell(int row, int col, bool, juce::Component* had) override {
        if (col == time || row >= getNumRows()) return delete had, nullptr;
        if (col == gone) {
            auto* d = dynamic_cast<Del*>(had);
            if (!d) delete had, d = new Del(*this);
            d->row = row, d->setVisible(!a.locked());
            return d;
        }
        auto* c = dynamic_cast<Cell*>(had);
        if (!c) delete had, c = new Cell(*this);
        c->row = row, c->col = col, c->setEditable(!a.locked(), false, false);
        if (!c->isBeingEdited()) c->setText(u8(text(row, col)), juce::dontSendNotification);
        return c;
    }
};

Arrangement::Arrangement(Model& x) : m(x), roll(std::make_unique<Roll>(*this)), live(std::make_unique<Live>(*this)), list(std::make_unique<List>(*this)) {
    tab_names = m.prefs->getBoolValue("tabNames", true);
    follow_back = std::make_unique<Button>("Follow is off: back to the playhead", [this] { follow_on(true); });
    addAndMakeVisible(toolbar), addAndMakeVisible(*roll), addAndMakeVisible(*live), addAndMakeVisible(bar_x), addAndMakeVisible(bar_y), addChildComponent(*follow_back), addChildComponent(inspector), addChildComponent(*list);
    for (auto* b : {&bar_x, &bar_y}) b->addListener(&bars), b->setAutoHide(false);
    use_part();
}
Arrangement::~Arrangement() { keep_draft(); }

const std::vector<umds::Beat>& Arrangement::lane_beats() const { static const std::vector<umds::Beat> none; return m.drill ? none : m.beats; }
std::string Arrangement::part_label() const {
    for (const auto* t : m.parts()) if (t->track_id == part->id) return Model::part_name(*t);
    return part->id;
}
int Arrangement::view_w() const { return roll->getWidth(); }
int Arrangement::view_h() const { return roll->getHeight(); }

juce::File Arrangement::kept_file() const {
    return juce::File(juce::String((Api::data() / "drafts").string())).getChildFile(juce::File::createLegalFileName(u8(m.song_id + "." + part->id)) + ".json");
}
namespace {
std::string sign(const Part& p) {  // what the part is, as saved
    std::size_t h = 17;
    const auto mix = [&](auto v) { h = h * 1'000'003 ^ std::hash<decltype(v)>{}(v); };
    for (const auto& n : p.notes) mix(n->note_id), mix(n->pitch_midi), mix(n->start_sec), mix(n->duration_sec);
    for (const auto& c : p.chords) mix(c.chord_id), mix(c.symbol), mix(c.start_sec), mix(c.end_sec);
    for (const auto& s : p.sections) mix(s.section_id), mix(s.label), mix(s.start_sec), mix(s.end_sec);
    return std::to_string(h);
}
}  // namespace

void Arrangement::use_part() {
    if (!clip && part == m.part) return;
    keep_draft();
    const bool other = clip || !part || !m.part || part->id != m.part->id || draft_song != m.song_id;
    clip = nullptr, faint.clear();
    part = m.part, draft_song = m.song_id, picked.clear(), sel_kind = none, sel_id.clear();
    if (other) trail = {}, status.clear(), fresh = true;
    if (!part) return sheet = nullptr, draft = nullptr, sure.clear(), resized();
    sheet = part_sheet(Draft{part->notes, part->chords, part->sections}), draft_file = kept_file();
    if (!m.drill && draft_file.existsAsFile()) {  // edits made before and not saved
        const auto j = json::parse(draft_file.loadFileAsString().toStdString(), nullptr, false);
        if (text(j, "base") == sign(*part)) {
            try {
                Draft kept;
                for (const auto& n : j["notes"]) kept.notes.push_back(std::make_shared<umds::Note>(n.get<umds::Note>()));
                kept.chords = j["chords"].get<std::vector<umds::Chord>>(), kept.sections = j["sections"].get<std::vector<umds::Section>>();
                sheet->change(std::move(kept), kKept);
            } catch (const std::exception&) {}  // of another version: the part as it is saved
        }
    }
    draft = sheet->now();
    least_top = 0, can_hide = false;
    for (const auto& n : part->notes) if (!mine(n->source)) least_top = std::max(least_top, n->confidence), can_hide |= n->confidence < .99;
    can_hide &= !m.drill;
    edited();
    if (other) {
        resized();  // the first measure, for where to look
        scroll_to(0, 0, false), keep_rows(0);
    }
}
void Arrangement::use_clip(te::MidiClip* c) {
    if (c == clip.get()) return;
    if (!c) return use_part();
    keep_draft();
    const auto* p = m.project();
    clip = c, sheet = clip_sheet(*c, p ? p->bpm : 120), draft_file = juce::File(), draft_song.clear();
    auto about = std::make_shared<Part>();  // what the roll says of its part
    const auto said = [&](const char* k) { return c->state[juce::Identifier(k)].toString().toStdString(); };
    about->id = c->getName().toStdString(), about->instrument = c->getTrack() ? c->getTrack()->getName().toStdString() : about->id;
    about->role = said("f0_role"), about->provenance = said("f0_provenance"), about->algorithm = said("f0_algorithm");
    draft = sheet->now(), about->notes = draft->notes, part = about;
    picked.clear(), sel_kind = none, sel_id.clear(), trail = {}, status.clear(), fresh = true;
    least_top = 0, can_hide = false;
    for (const auto& n : draft->notes) if (!mine(n->source)) least_top = std::max(least_top, n->confidence), can_hide |= n->confidence < .99;
    edited();
    resized(), scroll_to(0, 0, false), keep_rows(0);
}
void Arrangement::keep_draft() {
    if (!draft || m.drill || !part || part->role == "drill" || draft_file == juce::File()) return;
    if (!sheet->can_undo()) { draft_file.deleteFile(); return; }
    json notes = json::array();
    for (const auto& n : draft->notes) notes.push_back(*n);
    draft_file.getParentDirectory().createDirectory();
    draft_file.replaceWithText(u8(json{{"base", sign(*part)}, {"notes", std::move(notes)}, {"chords", draft->chords}, {"sections", draft->sections}}.dump()));
}

void Arrangement::edited() {
    if (clip) faint = sheet->others();
    sure = surer(draft->notes, m.hide);
    make_toolbar(), make_inspector(), resized(), roll_again();
    juce::Timer::callAfterDelay(400, [self = SafePointer<Arrangement>(this), n = ++keeping] { if (self && self->keeping == n) self->keep_draft(); });  // after a pause, not on every step
}
void Arrangement::change(Draft next, const std::string& what) {
    sheet->change(std::move(next), what);
    status.clear(), draft = sheet->now();
    edited();
}
void Arrangement::back(int k) { sheet->back(k), draft = sheet->now(), edited(); }
void Arrangement::forward(int k) { sheet->forward(k), draft = sheet->now(), edited(); }
void Arrangement::edit_notes(const std::set<std::string>& ids, const std::string& what, const std::function<void(umds::Note&)>& how) {
    change(with_notes(*draft, ids, how), what);
}
void Arrangement::remove_selected() {
    if (locked() || sel_kind == none) return;
    auto next = *draft;
    const auto kind = sel_kind;
    std::set<std::string> gone(picked.begin(), picked.end());
    gone.insert(sel_id);
    if (kind == note) std::erase_if(next.notes, [&](const auto& n) { return gone.contains(n->note_id); });
    if (kind == chord) std::erase_if(next.chords, [&](const auto& c) { return gone.contains(c.chord_id); });
    if (kind == section) std::erase_if(next.sections, [&](const auto& s) { return gone.contains(s.section_id); });
    picked.clear(), sel_kind = none, sel_id.clear();
    change(std::move(next), kind == note ? gone.size() > 1 ? "Remove " + many(gone.size(), "notes") : "Remove note" : kind == chord ? "Remove chord" : "Remove section");
}
std::set<std::string> Arrangement::picked_or_all() const {
    std::set<std::string> ids(picked.begin(), picked.end());
    if (sel_kind != note || ids.empty()) for (const auto& n : draft->notes) ids.insert(n->note_id);
    return ids;
}
void Arrangement::copy_selected(bool cut) {
    if (sel_kind != note) return;
    std::vector<umds::Note> v;
    for (const auto& n : draft->notes) if (std::find(picked.begin(), picked.end(), n->note_id) != picked.end()) v.push_back(*n);
    if (v.empty()) return;
    copy_notes(note_board(), v);
    if (cut) remove_selected();
}
void Arrangement::paste_at_playhead() {
    if (locked() || note_board().notes.empty()) return;
    double at = m.loop.to > 0 ? m.loop.from : 0;
    if (const auto* p = m.project(); p && clip) at = p->edit->getTransport().getPosition().inSeconds() - clip->getPosition().getStart().inSeconds();
    auto next = *draft;
    std::vector<std::string> ids;
    for (auto& n : paste_notes(note_board(), at, [] { return new_id("n"); })) ids.push_back(n.note_id), next.notes.push_back(std::make_shared<umds::Note>(std::move(n)));
    change(std::move(next), ids.size() > 1 ? "Paste " + many(ids.size(), "notes") : "Paste note");
    choose(ids);
}
void Arrangement::quantize_selected() {
    const auto& q = last_quantize();
    const double step = grid_seconds(q.grid, beat_sec);
    edit_notes(picked_or_all(), "Quantize", [&](umds::Note& x) { quantize(x, step, q); });
}
void Arrangement::legato_selected() {
    auto next = *draft;
    std::vector<umds::Note*> v;
    for (auto& p : next.notes) {
        if (std::find(picked.begin(), picked.end(), p->note_id) == picked.end()) continue;
        auto c = std::make_shared<umds::Note>(*p);
        c->source = "human_edit", c->confidence = 1, v.push_back(c.get()), p = std::move(c);
    }
    make_legato(v);
    change(std::move(next), "Make legato");
}
void Arrangement::choose(std::vector<std::string> ids, const std::string& primary) {
    sel_id = !primary.empty() ? primary : ids.empty() ? "" : ids.back(), sel_kind = ids.empty() ? none : note, picked = std::move(ids);
    make_inspector(), roll_again();
}
void Arrangement::pick(Kind k, const std::string& id) { picked.clear(), sel_kind = k, sel_id = id, make_inspector(), roll_again(); }
void Arrangement::save() {
    status = "Saving…", make_inspector();
    m.save_part(draft->notes, draft->chords, draft->sections, [self = SafePointer<Arrangement>(this)](const Api::Answer& a) {
        if (!self) return;
        if (a.ok()) self->sheet = part_sheet(*self->draft), self->status = "Saved. This part is now marked as checked by you.", self->draft_file.deleteFile();
        else self->status = "Not saved: " + a.error, self->m.toast(self->status);
        self->make_toolbar(), self->make_inspector();
    });
}

void Arrangement::changed(int what) {
    if (!clip && part != m.part) use_part();
    if (!draft) return;
    if (clip && !roll->drag.on && sheet->now() != draft) draft = sheet->now(), edited();  // the project's undo, or the clip moved
    if (what & (Model::kPart | Model::kTransport)) {
        if (locked() && (sel_kind != none || !picked.empty())) picked.clear(), sel_kind = none, sel_id.clear();
        sure = surer(draft->notes, m.hide), make_toolbar(), make_inspector(), resized(), roll_again();
    } else if (what & Model::kMarks) {
        sure = surer(draft->notes, m.hide);
        if (shown_count) shown_count->set(std::to_string(sure.size()) + " of " + std::to_string(draft->notes.size()), Token::text);
        measure(), roll_again();
        if (what & Model::kDock) make_toolbar(), resized();
    }
}

// --- geometry ---
double Arrangement::end() const {
    double e = std::max(4.0, m.length());
    if (draft) {
        for (const auto& n : draft->notes) e = std::max(e, n->start_sec + n->duration_sec);
        for (const auto& c : draft->chords) e = std::max(e, c.end_sec);
    }
    return e + 2;
}
void Arrangement::measure() {
    if (!draft) return;
    lo = 128, hi = 0;
    for (const auto& n : locked() ? sure : draft->notes) lo = std::min(lo, n->pitch_midi), hi = std::max(hi, n->pitch_midi);
    if (lo > hi) lo = 60, hi = 72;
    lo -= 3, hi = std::max(lo + 18, hi + 3);
    lanes = !m.drill && !clip, wave_h = !m.drill && !m.peaks.peaks.empty() ? kWave : 0;
    sec_top = kRuler + wave_h, chord_top = sec_top + (lanes ? kSections : 0), top_h = chord_top + (lanes ? kChords : 0);
    tab_h = m.kind == "harmonica" ? 30 : m.kind == "guitar" ? 74 : 0;
    row = std::clamp((view_h() - vel_h - top_h - tab_h) / (hi - lo + 1), 14, 24);  // bigger when there is room, to be read from an instrument
    const double bpm = m.bpm();
    beat_len = bpm > 0 ? 60 / bpm : 0;
    const auto& beats = lane_beats();
    beat_sec = beat_len > 0 ? beat_len : beats.size() > 1 ? (beats.back().time_sec - beats[0].time_sec) / double(beats.size() - 1) : .5;
    set_snap();
}
void Arrangement::set_snap() {
    const double wide = beat_sec * pps;
    div = snap_name == "Auto" ? (wide >= 96 ? 4 : wide >= 48 ? 2 : 1) : snap_name == "Beat" ? 1 : snap_name == "1/8" ? 2 : snap_name == "1/16" ? 4 : 0;
}
void Arrangement::resized() {
    auto r = getLocalBounds();
    const int th = toolbar.height_for(r.getWidth() - 20) + 10;
    toolbar.setBounds(r.removeFromTop(th).reduced(10, 5));
    const bool inspect = draft && !locked();
    inspector.setVisible(inspect);
    if (inspect) inspector.setBounds(r.removeFromRight(kInspector).withTrimmedLeft(1));
    for (int pass = 0; pass < 2; ++pass) {  // the row's height and the bars depend on each other
        const bool need_x = draft && kHead + end() * pps > r.getWidth(), need_y = draft && top_h + (hi - lo + 1) * row + tab_h > r.getHeight() - vel_h - (need_x ? 10 : 0);
        bar_x.setVisible(need_x), bar_y.setVisible(need_y);
        roll->setBounds(r.withTrimmedBottom(need_x ? 10 : 0).withTrimmedRight(need_y ? 10 : 0));
        measure();
    }
    live->setBounds(roll->getBounds());
    bar_x.setBounds(roll->getX() + kHead, roll->getBottom(), roll->getWidth() - kHead, 10), bar_y.setBounds(roll->getRight(), roll->getY(), 10, roll->getHeight());
    follow_back->setBounds(roll->getRight() - follow_back->wanted_width() - 14, roll->getBottom() - 40, follow_back->wanted_width(), 26);
    if (std::exchange(fresh, false) && draft && view_w() <= kHead) fresh = true;
    scroll_to(scroll_x, scroll_y, false);
    const bool rows = listing && draft;
    list->setVisible(rows), roll->setVisible(!rows), live->setVisible(!rows);
    if (rows) list->setBounds(r), bar_x.setVisible(false), bar_y.setVisible(false), follow_back->setVisible(false), list->update();
}
void Arrangement::paint(juce::Graphics& g) {
    g.fillAll(colour(Token::panel));
    g.setColour(colour(Token::raised)), g.fillRect(0, 0, getWidth(), toolbar.getBottom() + 5);
    g.setColour(colour(Token::border)), g.fillRect(0, toolbar.getBottom() + 4, getWidth(), 1);
    if (inspector.isVisible()) g.fillRect(inspector.getX() - 1, inspector.getY(), 1, inspector.getHeight());
}
void Arrangement::roll_again() { roll->repaint(), live->repaint(); }
void Arrangement::scroll_to(double x, double y, bool by_hand) {
    const int most_x = line().most(end(), view_w()), most_y = std::max(0, top_h + (hi - lo + 1) * row + tab_h - view_h() + vel_h);
    const int nx = std::clamp(int(std::lround(x)), 0, most_x), ny = std::clamp(int(std::lround(y)), 0, most_y);
    // Scrolled away by hand while the playhead runs: stop following, and say so.
    if (by_hand && nx != scroll_x && follow && m.playing) follow = false, follow_lost = true, follow_back->setVisible(true), make_toolbar(), toolbar.resized();
    if (nx != scroll_x || ny != scroll_y) scroll_x = nx, scroll_y = ny, roll_again();
    bar_x.setRangeLimits(0, kHead + end() * pps - kHead, juce::dontSendNotification), bar_x.setCurrentRange(scroll_x, view_w() - kHead, juce::dontSendNotification);
    bar_y.setRangeLimits(0, top_h + (hi - lo + 1) * row + tab_h, juce::dontSendNotification), bar_y.setCurrentRange(scroll_y, view_h() - vel_h, juce::dontSendNotification);
}
void Arrangement::set_pps(double v) {
    pps = Timeline::clamp_pps(v);
    const int had = div;
    resized();
    if (had != div && snap_name == "Auto" && !locked()) make_toolbar(), toolbar.resized();
    roll_again();
}
void Arrangement::zoom(double f, double px) {
    if (!draft) return;
    auto l = line();
    l.zoom(f, px, view_w());
    set_pps(l.pps), scroll_to(l.scroll_x, scroll_y, false);
}
void Arrangement::fit() { if (draft) set_pps((view_w() - kHead - 8) / end()), scroll_to(0, scroll_y, false); }
void Arrangement::follow_on(bool on) { follow = on, follow_lost = false, follow_back->setVisible(false), make_toolbar(), toolbar.resized(); }
// Following, the rows with the notes of the next two seconds stay in view.
void Arrangement::keep_rows(double t) {
    int low = 128, high = -1;
    for (const auto& n : sure) {
        if (n->start_sec >= t + 2) break;
        if (n->start_sec + n->duration_sec > t) low = std::min(low, n->pitch_midi), high = std::max(high, n->pitch_midi);
    }
    if (high < 0) return;
    const int top = (hi - high) * row, bottom = (hi - low + 1) * row, room = view_h() - vel_h - top_h - tab_h;
    if (top < scroll_y || bottom > scroll_y + room) scroll_to(scroll_x, (top + bottom - room) / 2, false);
}
double Arrangement::snap(double t, bool free) const { return line().snap(t, div, free); }
std::string Arrangement::tab_of(int p) const {
    if (m.kind == "harmonica") return harp_tab(p, m.key, m.layout).value_or("");
    const auto s = guitar_spot(p);
    return s ? std::to_string(s->first) + ":" + std::to_string(s->second) : "";
}
std::string Arrangement::name_of(int p) const {
    if (!tab_h || !tab_names) return note_name(p);
    const auto t = tab_of(p);
    return t.empty() ? "× " + note_name(p) : t;
}

// --- every frame ---
void Arrangement::frame() {
    if (!draft) return;
    auto j = m.now ? m.now->jam_now() : std::nullopt;
    if (j && (j->kind == "drill") != m.drill.has_value()) j.reset();
    std::vector<double> heard;
    const bool midi = profile(m.kind).midi;
    if (m.now && m.kind != "chords") {
        if (midi) for (const auto& k : m.now->keys) heard.push_back(k.note);
        else if (const auto& i = m.now->input; i && i->pitched && i->settled) heard.push_back(i->midi);
    }
    // The mic hears what was played a round trip ago, and the engine says when that was.
    if (j && j->elapsed >= 0) if (const auto at = midi ? std::optional(j->song_time()) : m.now->input ? m.now->input->song_time : std::nullopt) trail.extend(heard, *at, sure);
    const bool had = !last_heard.empty();
    if (!heard.empty() || ms() - last_heard_at > 150) { if (!heard.empty()) last_heard_at = ms(); last_heard = heard; }  // through short gaps
    if (j) {
        const double t = j->song_time();
        if (follow && j->elapsed > 0) {
            if (const auto to = line().follow(t, view_w())) scroll_to(*to, scroll_y, false);
            keep_rows(t);
        }
    }
    if (j || had || !last_heard.empty() || m.kind == "chords" || was_running) live->repaint();
    was_running = j.has_value();
}

// --- keys ---
bool Arrangement::key(const juce::KeyPress& k) {
    if (!draft) return false;
    const auto mods = k.getModifiers();
    const int c = k.getKeyCode();
    if (mods.isCommandDown() || (mods.isAltDown() && c != juce::KeyPress::leftKey && c != juce::KeyPress::rightKey)) return false;
    if (k.getTextCharacter() == '+') return zoom(1.5), true;  // where '+' is not on a key of its own
    if (sel_kind != note || locked()) return false;
    const std::set<std::string> ids(picked.begin(), picked.end());
    if (mods.isAltDown()) return edit_notes(ids, "Nudge", [&](umds::Note& n) { nudge(n, c == juce::KeyPress::leftKey ? -.01 : .01); }), true;  // 10 ms
    const auto of = ids.size() > 1 ? ", " + many(ids.size(), "notes") : "";
    const int step = mods.isShiftDown() ? 12 : 1;
    if (c == juce::KeyPress::upKey) return edit_notes(ids, "Change pitch" + of, [&](umds::Note& n) { n.pitch_midi = std::min(127, n.pitch_midi + step); }), true;
    if (c == juce::KeyPress::downKey) return edit_notes(ids, "Change pitch" + of, [&](umds::Note& n) { n.pitch_midi = std::max(0, n.pitch_midi - step); }), true;
    if (c == juce::KeyPress::leftKey) return edit_notes(ids, of.empty() ? "Move note" : "Move" + of, [&](umds::Note& n) { n.start_sec = snap(n.start_sec - grid_step()); }), true;
    if (c == juce::KeyPress::rightKey) return edit_notes(ids, of.empty() ? "Move note" : "Move" + of, [&](umds::Note& n) { n.start_sec = snap(n.start_sec + grid_step()); }), true;
    return false;
}
std::vector<Command> Arrangement::commands() {
    if (!draft) return {};
    std::vector<Command> c = {
        {follow ? "Stop following the playhead" : "Follow the playhead", "", [this] { follow_on(!follow); }},
        {"Discard changes", "", [this] { discard(); }, locked() || clip || !sheet->can_undo()},
        {listing ? "Show the piano roll" : "Show the notes as a list", "", [this] { listing = !listing, make_toolbar(), toolbar.resized(), resized(); }},
        {"Print the tab", "", [this] { print(); }, draft->notes.empty()},
    };
    auto& q = last_quantize();
    const auto sel = [this] { return picked_or_all(); };
    for (const auto& [name, edge] : {std::pair<const char*, Quantize::Edge>{"starts", Quantize::starts}, {"ends", Quantize::ends}, {"starts and ends", Quantize::both}})
        c.push_back({std::string("Quantize: ") + name, "", [&q, edge] { q.edge = edge; }, locked() || q.edge == edge});
    for (const double s : {.25, .5, .75, 1.0}) c.push_back({"Quantize strength: " + std::to_string(int(s * 100)) + "%", "", [&q, s] { q.strength = s; }, locked() || q.strength == s});
    for (const double s : {.5, .55, .6, 2.0 / 3}) c.push_back({"Quantize swing: " + std::to_string(int(std::lround(s * 100))) + "%", "", [&q, s] { q.swing = s; }, locked() || q.swing == s});
    for (const char* g : {"1/4", "1/8", "1/16", "1/8T", "1/16T"}) c.push_back({std::string("Quantize grid: ") + g, "", [&q, g] { q.grid = g; }, locked() || q.grid == g});
    const auto step_by = [this, sel](const char* what, double sec) { return [this, sel, what, sec] { edit_notes(sel(), what, [sec](umds::Note& x) { nudge(x, sec); }); }; };
    c.push_back({"Nudge 10 ms earlier", "Alt+←", step_by("Nudge", -.01), locked()});
    c.push_back({"Nudge 10 ms later", "Alt+→", step_by("Nudge", .01), locked()});
    for (const char* s : kSnaps) c.push_back({std::string("Snap: ") + s, "", [this, s] { snap_name = s, set_snap(), make_toolbar(), resized(); }, locked() || snap_name == s});
    return c;
}
bool Arrangement::can(juce::CommandID id) const {
    if (!draft) return false;
    switch (id) {
        case cmd::fit: case cmd::zoom_in: case cmd::zoom_out: case cmd::clear: return true;
        case cmd::undo: return !locked() && sheet->can_undo();
        case cmd::save: return !locked() && !clip && sheet->can_undo();
        case cmd::redo: return !locked() && sheet->can_redo();
        case cmd::select_all: return !locked();
        case cmd::remove: return !locked() && sel_kind != none;
        case cmd::copy: return sel_kind == note && !picked.empty();
        case cmd::cut: return !locked() && sel_kind == note && !picked.empty();
        case cmd::paste: return !locked() && !note_board().notes.empty();
        case cmd::quantize: return !locked() && !draft->notes.empty();
        case cmd::legato: return !locked() && sel_kind == note && picked.size() > 1;
        case cmd::export_song: return !draft->notes.empty() && !ask;
        default: return false;
    }
}
std::string Arrangement::name(juce::CommandID id) const {
    if (id == cmd::undo || id == cmd::redo) {
        const auto s = !sheet ? std::vector<std::string>{} : id == cmd::undo ? sheet->undo_steps() : sheet->redo_steps();
        return (id == cmd::undo ? "Undo" : "Redo") + (s.empty() ? "" : ": " + s[0]);
    }
    if (id == cmd::save) return "Save changes";
    return {};
}
void Arrangement::act(juce::CommandID id) {
    if (!can(id)) return;
    switch (id) {
        case cmd::fit: return fit();
        case cmd::zoom_in: return zoom(1.5);
        case cmd::zoom_out: return zoom(1 / 1.5);
        case cmd::clear: return choose({});
        case cmd::undo: return back(1);
        case cmd::redo: return forward(1);
        case cmd::save: return save();
        case cmd::remove: return remove_selected();
        case cmd::copy: return copy_selected(false);
        case cmd::cut: return copy_selected(true);
        case cmd::paste: return paste_at_playhead();
        case cmd::quantize: return quantize_selected();
        case cmd::legato: return legato_selected();
        case cmd::export_song: return export_dialog();
        case cmd::select_all: { std::vector<std::string> all; for (const auto& n : draft->notes) all.push_back(n->note_id); return choose(all); }
        default: return;
    }
}
std::vector<umds::Note> Arrangement::notes_now() const {
    std::vector<umds::Note> v;
    if (draft) for (const auto& n : draft->notes) v.push_back(*n);
    return v;
}
int Arrangement::tab_format() const { return m.kind == "harmonica" ? ExportJob::harmonica_tab : m.kind == "guitar" ? ExportJob::guitar_tab : ExportJob::note_names; }
void Arrangement::export_dialog() {
    if (!draft || ask) return;
    ask = std::make_unique<juce::AlertWindow>("Export", u8(part_label()), juce::MessageBoxIconType::NoIcon, this);
    ask->addComboBox("format", {m.kind == "harmonica" || m.kind == "guitar" ? "Tab" : "Note names", "CSV", ".f0c", "MIDI", "MusicXML"}, "Format");
    if (m.hide > 0) ask->addTextBlock("Tab and MusicXML leave out the hidden notes.");
    ask->addButton("Export", 1, juce::KeyPress(juce::KeyPress::returnKey));
    ask->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    ask->enterModalState(true, juce::ModalCallbackFunction::create([self = SafePointer<Arrangement>(this)](int choice) {
        if (!self) return;
        const int i = self->ask->getComboBoxComponent("format")->getSelectedItemIndex();
        self->ask.reset();
        if (choice != 1 || !self->draft) return;
        const auto f = ExportJob::Format(std::array{self->tab_format(), int(ExportJob::csv), int(ExportJob::f0c), int(ExportJob::midi), int(ExportJob::musicxml)}[std::size_t(std::clamp(i, 0, 4))]);
        const auto ext = juce::String(ExportJob::extension(f));
        const auto name = juce::File::createLegalFileName(u8(self->part_label()));
        self->chooser = std::make_unique<juce::FileChooser>("Export as", juce::File::getSpecialLocation(juce::File::userMusicDirectory).getChildFile((name.isEmpty() ? "Part" : name) + ext), "*" + ext);
        self->chooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
                                   [self, f, ext](const juce::FileChooser& c) {
            const auto file = c.getResult().withFileExtension(ext);
            if (!self || c.getResult() == juce::File()) return;
            const auto notes = self->notes_now();
            const double bpm = self->m.bpm() > 0 ? self->m.bpm() : 120;
            bool ok = false;
            if (f == ExportJob::midi) {
                if (juce::FileOutputStream out(file); out.openedOk() && out.setPosition(0) && out.truncate().wasOk()) ok = notes_midi(notes, bpm).writeTo(out), out.flush(), ok = ok && out.getStatus().wasOk();
            } else {
                ScoreOptions o;
                o.bpm = bpm, o.hide = self->m.hide, o.key = self->m.key.empty() ? "C" : self->m.key, o.title = self->part_label();
                ok = file.replaceWithText(u8(notes_text(notes, f, o)), false, false, "\n");
            }
            self->m.toast(ok ? "Exported: " + file.getFullPathName().toStdString() : "Could not write " + file.getFullPathName().toStdString());
        });
    }), false);
}
void Arrangement::print() {
    if (!draft) return;
    ScoreOptions o;
    o.bpm = m.bpm() > 0 ? m.bpm() : 120, o.hide = m.hide, o.key = m.key.empty() ? "C" : m.key, o.title = part_label();
    const auto esc = [](const std::string& s) { return u8(s).replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;"); };
    const auto f = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("f0craft-print.html");
    const auto page = "<!doctype html><html><head><meta charset=\"utf-8\"><title>" + esc(o.title) + "</title></head><body onload=\"print()\"><h1>" + esc(o.title)
                      + "</h1><pre style=\"font-size:14pt\">" + esc(notes_text(notes_now(), ExportJob::Format(tab_format()), o)) + "</pre></body></html>";
    if (!f.replaceWithText(page, false, false, "\n") || !juce::URL(f).launchInDefaultBrowser()) m.toast("Could not open the page to print");
}
void Arrangement::discard() { sheet = part_sheet(Draft{part->notes, part->chords, part->sections}), draft = sheet->now(), picked.clear(), sel_kind = none, sel_id.clear(), edited(); }

// --- the tools above ---
void Arrangement::make_toolbar() {
    toolbar.refill([this] {
        shown_count = nullptr;
        if (!part) return;
        auto& t = toolbar;
        const bool still = locked(), checked = part->provenance == "human_verified";
        if (m.drill) t.make<Button>("‹ Back to the song", [this] { m.practise({}); }).enabled(!m.playing);
        else if (clip) {
            t.make<Button>("‹ Back to tracks", [this] { if (on_close) on_close(); });
            t.make<Swatch>(part_colour(part_swatch(part->instrument, part->id)));
            t.make<Text>(part->id);
        } else {
            auto pick_part = std::make_unique<Row>(8, false);
            pick_part->make<Text>("Part", Token::muted);
            pick_part->make<Swatch>(part_colour(part_swatch(part->instrument, part->id)));
            auto& s = pick_part->make<Select>("Part");
            std::vector<std::pair<std::string, std::string>> o;
            for (const auto* x : m.parts()) o.emplace_back(x->track_id, Model::part_name(*x) + " (" + std::to_string(x->notes.size()) + " notes" + (x->provenance == "human_verified" ? ", checked" : "") + ")");
            s.options(o, m.track_id), s.setEnabled(!m.playing), s.on_choose = [this](const std::string& id) { m.show_part(id); };
            t.add(std::move(pick_part));
            std::vector<std::unique_ptr<Button>> b;
            b.push_back(std::make_unique<Button>("Practise", [this] { m.set_edit(false); }));
            b.back()->lit(!m.edit).tip(with_keys("Play along: a click changes nothing", cmd::edit));
            b.push_back(std::make_unique<Button>(dirty() && !m.edit ? "Edit (unsaved)" : "Edit", [this] { m.set_edit(true); }));
            b.back()->lit(m.edit).tip(with_keys(dirty() ? "There are changes you have not saved" : "Correct notes, chords and sections", cmd::edit));
            t.add(group(std::move(b)));
        }
        if (can_hide && !m.playing) {
            auto r = std::make_unique<Row>(8, false);
            r->make<Text>("Hide unsure notes", Token::muted);
            auto& s = r->make<Slide>("Hide unsure notes", 0, least_top, .01, m.hide);
            s.setTooltip("The notes the analysis was least sure of go first. They are not shown, played or scored, but nothing is deleted.");
            s.onValueChange = [this, &s] { m.set_hide(s.getValue()); };
            shown_count = &r->make<Text>(std::to_string(sure.size()) + " of " + std::to_string(draft->notes.size()));
            t.add(std::move(r));
        }
        if (still && (m.playing || !can_hide || m.marks())) {
            if (m.playing) t.add(legend("Your playing:", {{"hit", "right"}, {"octave", "another octave"}, {"other", "another note"}}));
            else if (m.marks()) t.add(marks_legend("Your take:"));
            else if (!m.drill && m.loop.to <= 0) t.make<Text>(std::string("Drag along the bar numbers") + (draft->sections.empty() ? "" : ", or click a section,") + " to loop it", Token::muted);
        }
        t.make<Space>();
        std::vector<std::unique_ptr<Button>> view;
        view.push_back(std::make_unique<Button>("Roll", [this] { listing = false, make_toolbar(), toolbar.resized(), resized(); })), view.back()->lit(!listing).tip("The notes on the piano roll");
        view.push_back(std::make_unique<Button>("List", [this] { listing = true, make_toolbar(), toolbar.resized(), resized(); })), view.back()->lit(listing).tip("The notes one per row, to retype or delete");
        t.add(group(std::move(view)));
        if (!still) {
            auto s = std::make_unique<Select>("Snap");
            std::vector<std::pair<std::string, std::string>> o;
            for (const char* k : kSnaps) o.emplace_back(k, std::string(k) == "Auto" && snap_name == "Auto" ? std::string("Auto (") + (div == 1 ? "beat" : div == 2 ? "1/8" : "1/16") + ")" : k);
            s->options(o, snap_name), s->setTooltip("Where notes and the loop land. Hold Alt to place freely.");
            s->on_choose = [this](const std::string& k) { snap_name = k, set_snap(); };
            t.add(labelled("Snap", std::move(s)));
        }
        std::vector<std::unique_ptr<Button>> z;
        z.push_back(std::make_unique<Button>("−", [this] { zoom(1 / 1.5); })), z.back()->tip(with_keys("Zoom out", cmd::zoom_out));
        z.push_back(std::make_unique<Button>("+", [this] { zoom(1.5); })), z.back()->tip(with_keys("Zoom in", cmd::zoom_in));
        z.push_back(std::make_unique<Button>("Fit", [this] { fit(); })), z.back()->tip(with_keys("Fit the whole song", cmd::fit));
        t.add(group(std::move(z)));
        t.make<Button>("Follow", [this] { follow_on(!follow); }).lit(follow).tip("Keep the playhead in view");
        if (m.kind == "harmonica" || m.kind == "guitar")
            t.make<Button>("Tab on notes", [this] { tab_names = !tab_names, m.prefs->setValue("tabNames", tab_names), make_toolbar(), toolbar.resized(), roll_again(); }).lit(tab_names)
                .tip(m.kind == "harmonica" ? "Holes on the notes instead of their names: − is draw, each ' a half-step bend" : "String:fret on the notes instead of their names");
        t.make<Button>("Velocities", [this] { vel_h = vel_h ? 0 : 90, make_toolbar(), toolbar.resized(), resized(), roll_again(); }).lit(vel_h > 0).tip("A lane under the roll with the strength of each note");
        if (!still) {
            std::vector<std::unique_ptr<Button>> h;
            const bool undo = sheet->can_undo();
            h.push_back(std::make_unique<Button>("Undo", [this] { back(1); })), h.back()->enabled(undo).tip(with_keys("Undo", cmd::undo));
            h.push_back(std::make_unique<Button>("Redo", [this] { forward(1); })), h.back()->enabled(sheet->can_redo()).tip(with_keys("Redo", cmd::redo));
            t.add(group(std::move(h)));
            if (!clip) t.make<Button>(undo ? "Save changes" : checked ? "Checked" : "Mark as checked", [this] { save(); }, Button::primary_small).enabled(undo || !checked)
                .tip(undo ? with_keys("Not saved yet, but kept on this computer", cmd::save) : checked ? "You have checked or corrected this part" : "Say that the notes are right as they are");
        }
    });
}

// The selected note, chord or section, with every field the analysis gave it; else the part.
void Arrangement::make_inspector() {
    if (locked() || !draft) return;
    auto& c = inspector_column;
    const auto how_sure = [&](double conf, const std::string& source) {
        if (mine(source)) return c.make<Text>("set by you", Token::muted), void();
        auto& r = c.make<Row>(6, true);
        r.make<Meter>(conf), r.make<Text>(percent(conf) + " sure, from " + source_name(source), Token::muted);
    };
    const auto field = [&](Group& to, const std::string& label, double v, int places, std::function<void(double)> set) {
        auto f = std::make_unique<Field>(label, fixed(v, places), [set](const std::string& s) { if (const auto x = juce::String(s); x.containsOnly("0123456789.-")) set(x.getDoubleValue()); });
        f->width = 104;
        auto& col = to.make<Column>(4);
        col.make<Text>(label, Token::muted), col.add(std::move(f));
    };
    c.refill([&] {
        const auto id = sel_id;
        if (picked.size() > 1) {
            c.make<Text>(many(picked.size(), "notes"), Token::text, 1.08f, true);
            c.make<Text>("Drag one to move them all, Alt-drag to copy them. Arrow keys nudge them, Shift by an octave.", Token::muted);
        } else if (sel_kind == note) {
            const auto it = std::find_if(draft->notes.begin(), draft->notes.end(), [&](const auto& n) { return n->note_id == id; });
            if (it == draft->notes.end()) return;
            const auto& n = **it;
            c.make<Text>("Note " + note_name(n.pitch_midi), Token::text, 1.08f, true), how_sure(n.confidence, n.source);
            if (const auto* marks = m.marks()) if (const auto k = marks->find(id); k != marks->end())
                c.make<Text>(std::string("In the selected take: ") + (k->second == Mark::hit ? "played on time" : k->second == Mark::missed ? "missed" : k->second == Mark::early ? "played early" : "played late"),
                             k->second == Mark::hit ? Token::on : k->second == Mark::early ? Token::early : Token::late, 1, true);
            auto& r = c.make<Row>(12, true);
            auto& pitch = r.make<Column>(4);
            pitch.make<Text>("Pitch", Token::muted);
            auto& step = pitch.make<Row>(6, false);
            step.make<Button>("−", [this, id] { edit_notes({id}, "Change pitch", [](umds::Note& x) { x.pitch_midi = std::max(0, x.pitch_midi - 1); }); }).tip("Down a semitone").id = "down";
            step.make<Text>(note_name(n.pitch_midi), Token::text, 1, true);
            step.make<Button>("+", [this, id] { edit_notes({id}, "Change pitch", [](umds::Note& x) { x.pitch_midi = std::min(127, x.pitch_midi + 1); }); }).tip("Up a semitone").id = "up";
            field(r, "Start (s)", n.start_sec, 3, [this, id](double v) { edit_notes({id}, "Move note", [v](umds::Note& x) { x.start_sec = std::max(0.0, v); }); });
            field(r, "Length (s)", n.duration_sec, 3, [this, id](double v) { edit_notes({id}, "Change length", [v](umds::Note& x) { x.duration_sec = std::max(.01, v); }); });
            if (n.velocity) field(r, "Velocity", *n.velocity, 0, [this, id](double v) { edit_notes({id}, "Change velocity", [v](umds::Note& x) { x.velocity = std::clamp(int(std::lround(v)), 1, 127); }); });
            if (std::abs(n.cents_offset) >= .5) c.make<Text>("Sung or played " + std::to_string(std::lround(std::abs(n.cents_offset))) + " cents " + (n.cents_offset > 0 ? "sharp" : "flat") + " of " + note_name(n.pitch_midi) + ".", Token::muted);
        } else if (sel_kind == chord) {
            const auto it = std::find_if(draft->chords.begin(), draft->chords.end(), [&](const auto& x) { return x.chord_id == id; });
            if (it == draft->chords.end()) return;
            const auto ch = *it;
            const auto apply = [this, id](const std::string& s) {
                const auto parsed = parse_chord(s);
                if (!parsed) return status = "Not saved: “" + s + "” isn't a chord symbol this editor reads. Try G, Am7 or D/F#.", make_inspector(), resized();
                auto next = *draft;
                for (auto& x : next.chords)
                    if (x.chord_id == id) x.symbol = juce::String::fromUTF8(s.c_str()).trim().toStdString(), x.root = parsed->root, x.quality = parsed->quality, x.bass = parsed->bass, x.alternatives.clear(), x.source = "human_edit", x.confidence = 1;
                change(std::move(next), "Chord to " + s);
            };
            c.make<Text>("Chord " + ch.symbol, Token::text, 1.08f, true), how_sure(ch.confidence, ch.source);
            c.make<Text>("Symbol", Token::muted), c.make<Field>("Symbol", ch.symbol, apply, "G, Am7, D/F#");
            if (!ch.alternatives.empty()) c.make<Text>("The analysis also considered", Token::muted);
            for (const auto& a : ch.alternatives) c.make<Button>(a.symbol + "   " + percent(a.confidence), [apply, s = a.symbol] { apply(s); });
            c.make<Text>(fine_clock(ch.start_sec) + " to " + fine_clock(ch.end_sec), Token::muted);
        } else if (sel_kind == section) {
            const auto it = std::find_if(draft->sections.begin(), draft->sections.end(), [&](const auto& x) { return x.section_id == id; });
            if (it == draft->sections.end()) return;
            const auto s = *it;
            c.make<Text>("Section", Token::text, 1.08f, true), how_sure(s.confidence, s.source);
            c.make<Text>("Name", Token::muted), c.make<Field>("Name", s.label, [this, id](const std::string& v) {
                auto next = *draft;
                for (auto& x : next.sections) if (x.section_id == id) x.label = v, x.source = "human_edit", x.confidence = 1;
                change(std::move(next), "Rename section");
            });
            c.make<Text>(fine_clock(s.start_sec) + " to " + fine_clock(s.end_sec), Token::muted);
            c.make<Button>("Loop this section", [this, s] { m.set_loop({s.start_sec, s.end_sec}); });
        } else {
            double conf = 0;
            for (const auto& n : draft->notes) conf += n->confidence;
            const auto weak = std::count_if(draft->chords.begin(), draft->chords.end(), [](const auto& x) { return !mine(x.source) && x.confidence < .4; });
            c.make<Text>("This part", Token::text, 1.08f, true);
            c.make<Text>(part->provenance == "human_verified" ? "Checked by you." : "Found by " + (part->algorithm.empty() ? "analysis" : part->algorithm) + ", not checked yet.", Token::muted);
            auto& facts = c.make<Column>(6);
            const auto fact = [&](const std::string& k, const std::string& v) { auto& r = facts.make<Row>(8, false); r.make<Text>(k, Token::muted), r.make<Space>(), r.make<Text>(v); };
            fact("Notes", std::to_string(draft->notes.size())), fact("Average note confidence", percent(draft->notes.empty() ? 0 : conf / double(draft->notes.size())));
            fact("Chords", std::to_string(draft->chords.size()) + (weak ? ", " + std::to_string(weak) + " uncertain" : "")), fact("Sections", std::to_string(draft->sections.size()));
            if (const auto hidden = draft->notes.size() - sure.size(); hidden > 0)
                c.make<Button>("Remove the " + std::to_string(hidden) + " hidden " + (hidden == 1 ? "note" : "notes"), [this, hidden] { change({sure, draft->chords, draft->sections}, "Remove " + many(hidden, "unsure notes")); });
            if (m.marks()) c.add(marks_legend());
            c.make<Rule>();
            auto& keys = c.make<Column>(6);
            for (const char* s : {"[Space] play or stop", "Drag the ruler to loop a stretch", "Double-click a lane to add", "[←] [→] [↑] [↓] nudge, [Shift] for an octave", "[Del] remove, [Ctrl] + [Z] undo", "[Shift] click or drag a box to select, [Alt] drag to copy", "[Z] fit the song, [Ctrl] wheel zoom"})
                keys.add(keyed(s));
            if (const auto us = sheet->undo_steps(), rs = sheet->redo_steps(); !us.empty() || !rs.empty()) {  // the nearest first
                c.make<Rule>(), c.make<Text>("History", Token::text, 1.08f, true);
                auto& h = c.make<Column>(2);
                const auto step = [&](const std::string& what, bool on, bool undone, std::function<void()> f) { auto& b = h.make<Button>(what, std::move(f), Button::plain); b.left = b.grow = true, b.ink = undone ? Token::muted : Token::text, b.keys = on ? "now" : ""; };
                step(clip ? "As opened" : "As saved", us.empty(), false, [this, k = int(us.size())] { back(k); });
                for (int i = std::min(12, int(us.size())) - 1; i >= 0; --i) step(us[std::size_t(i)], i == 0, false, [this, i] { back(i); });
                for (int i = 0; i < std::min(8, int(rs.size())); ++i) step(rs[std::size_t(i)], false, true, [this, i] { forward(i + 1); });
            }
        }
        if (sel_kind != none) c.make<Button>("Remove", [this] { remove_selected(); }, Button::danger);
        if (!status.empty()) c.make<Text>(status, status.starts_with("Not saved") ? Token::error : Token::muted);
    });
    inspector.fit();
}

}  // namespace f0craft::desk
