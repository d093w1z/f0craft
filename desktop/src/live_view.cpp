#include "live_view.hpp"

#include "helper.hpp"
#include "plugins.hpp"

#include <algorithm>
#include <cmath>

namespace f0craft::desk {

namespace {
constexpr double kSeconds = 6, kLowest = -250, kHighest = 50;
constexpr int kLow = 21, kHigh = 108;  // A0 to C8
using J = juce::Justification;

// The maps light the heard note also while it settles; the scopes keep grey for the way there.
juce::Colour lit(const std::string& s) { return s == "transition" || s == "unpitched" ? colour(Token::stable) : state_colour(s); }
void put(juce::Graphics& g, const std::string& s, juce::Rectangle<float> r, float size, Token c, J j = J::centred, bool bold = false) {
    g.setColour(colour(c)), g.setFont(font(size / kRem, bold)), g.drawText(u8(s), r, j, false);
}
void dashed_line(juce::Graphics& g, float x0, float y, float x1) { const float d[] = {4, 6}; g.drawDashedLine({x0, y, x1, y}, d, 2, 1); }
}  // namespace

juce::Colour state_colour(const std::string& s) {
    return colour(s == "vibrato" ? Token::vibrato : s == "bend" || s == "bend_hold" ? Token::bend : s == "stable" ? Token::stable : Token::muted);
}
std::string port_label(const std::string& p) { return p.substr(0, p.find(':')); }

LiveView::LiveView(Model& x) : m(x) { setTitle("Live"), setInterceptsMouseClicks(false, false); }
void LiveView::changed(int) {
    if (m.kind != kind || m.key != key) kind = m.kind, key = m.key, pitch.clear(), cents.clear(), resized();
    repaint();
}
std::string LiveView::hint() const {
    const std::string map = kind == "harmonica" ? "Harmonica holes: blow above, draw below, bends beyond; the note being heard lit" : kind == "guitar" ? "Fretboard: every place the note being heard can be played"
        : kind == "chords" ? "The notes of the chord being heard, from its root up" : kind == "piano" ? "Keyboard: the note being heard outlined" : "Keyboard: held keys, and the note being heard outlined";
    return map + "." + (kind == "keyboard" || kind == "piano" ? " While the Studio plays a part, the key to play now is filled in blue and the next one dashed."
        : kind == "chords" ? " While the Studio plays a song, the chord to play now is filled in blue and the next one dashed." : " The Studio shows the same note while you play along.");
}
void LiveView::resized() {
    auto r = getLocalBounds().reduced(20, 18);
    hint_ = r.removeFromBottom(24), r.removeFromBottom(10);
    map_ = r.removeFromBottom(kind == "harmonica" || kind == "guitar" ? 170 : 110), r.removeFromBottom(16);
    left_ = r.removeFromLeft(std::clamp(r.getWidth() / 4, 220, 320)), r.removeFromLeft(20), scope_ = r;
}

void LiveView::frame() {
    if (!m.now) return;
    const auto& t = *m.now;
    now = t.clock + std::chrono::duration<double>(std::chrono::steady_clock::now() - t.received).count();
    if (const auto& a = t.input; a && a->at != last_at) {
        last_at = a->at;
        const bool harp = a->pitched && a->harp;
        pitch.push_back({a->at, a->pitched ? std::optional(a->midi) : std::nullopt, a->state, ""});
        // Cents below the open reed: a full-step bend is on the −2 line.
        cents.push_back({a->at, harp ? std::optional(std::clamp(a->harp->bend * 100 + a->cents, kLowest, kHighest)) : std::nullopt, harp ? a->state : "unpitched",
                         harp ? (a->harp->draw ? "−" : "") + std::to_string(a->harp->hole) : ""});
    }
    for (auto* q : {&pitch, &cents}) while (!q->empty() && q->front().t < now - kSeconds) q->pop_front();

    keys = t.keys;
    if (kind == "chords") {  // a heard chord is shown as its notes, for as long as it sounds
        keys.clear();
        const auto name = t.chord ? t.chord->symbol : "";
        if (name != chord) chord = name, chord_on = t.chord ? t.chord->at : 0;
        if (t.chord) for (const int n : chord_tones(t.chord->root, t.chord->quality)) keys.push_back({n, int(std::lround(40 + 87 * t.chord->confidence)), chord_on, {}, false});
    }
    std::set<std::pair<double, int>> held;
    for (const auto& k : keys) held.emplace(k.on, k.note);
    if (kind != "chords") for (const auto& k : m.pressed) if (!held.contains({k.on, k.note})) keys.push_back(k);  // let go again since the last picture
    for (const auto& k : keys) bars.try_emplace({k.on, k.note}, Bar{k.note, k.on, {}, {}});
    const double wheel = t.bend_cents / 100;
    for (auto it = bars.begin(); it != bars.end();) {
        auto& b = it->second;
        if (!b.off && !held.contains(it->first)) b.off = now;
        if (!b.off && kind != "chords" && (!b.bend.empty() || std::abs(wheel) >= .01)) {
            if (b.bend.empty()) b.on < now - .1 ? b.bend.emplace_back(now, 0) : b.bend.emplace_back(b.on, wheel);  // moved since, or already when struck
            if (b.bend.back().second != wheel) b.bend.emplace_back(now, wheel);
        }
        it = b.off && *b.off < now - kSeconds ? bars.erase(it) : std::next(it);
    }
    if (isShowing()) repaint();
}

void LiveView::paint(juce::Graphics& g) {
    g.fillAll(colour(Token::app));
    draw_readout(g, left_.toFloat());
    const auto panel = [&](juce::Rectangle<int> r) { g.setColour(colour(Token::panel)), g.fillRoundedRectangle(r.toFloat(), 6); };
    panel(scope_);
    const auto clipped = [&](juce::Rectangle<int> r, auto draw) { juce::Graphics::ScopedSaveState s(g); g.reduceClipRegion(r), draw(r.toFloat()); };
    clipped(scope_, [&](auto r) { kind == "harmonica" ? draw_bends(g, r) : draw_pitch(g, r); });
    if (kind == "harmonica" || kind == "guitar") panel(map_);
    clipped(map_, [&](auto r) { kind == "harmonica" ? draw_harp(g, r) : kind == "guitar" ? draw_fretboard(g, r) : draw_keyboard(g, r); });
    put(g, hint(), hint_.toFloat(), kRem, Token::muted, J::topLeft);
}
void LiveView::draw_readout(juce::Graphics& g, juce::Rectangle<float> r) {
    const auto& o = m.readout;
    if (!o) return g.setColour(colour(Token::muted)), g.setFont(font(2.5f)), g.drawFittedText(u8(profile(kind).hint), r.toNearestInt(), J::centredLeft, 3, 1);
    const bool harp = kind == "harmonica";
    const float faded = o->faded ? .45f : 1;
    float size = std::clamp(float(getWidth()) * .11f / kRem, 6.25f, 11.25f);
    while (size > 2.5f && text_width(font(size, true), u8(o->big)) > r.getWidth()) size *= .9f;
    const float big = size * kRem * .95f, detail = o->detail.empty() ? 0 : 46, numbers = o->cents.empty() ? 0 : 34, state = harp ? 22 : 0;
    r = r.withSizeKeepingCentre(r.getWidth(), big + detail + numbers + state);
    g.setColour(state_colour(o->state).withMultipliedAlpha(faded)), g.setFont(font(size, true)), g.drawText(u8(o->big), r.removeFromTop(big), J::centredLeft, false);
    g.setColour(colour(Token::text).withMultipliedAlpha(faded));
    if (detail > 0) g.setFont(font(1.45f)), g.drawFittedText(u8(o->detail), r.removeFromTop(detail).withTrimmedTop(6).toNearestInt(), J::topLeft, 2, 1);
    if (numbers > 0) {
        const auto line = r.removeFromTop(numbers);
        const auto f = font(1.7f);
        g.setFont(f), g.drawText(u8(o->cents), line, J::centredLeft, false);
        g.setColour(colour(Token::muted).withMultipliedAlpha(faded)), g.drawText(u8(o->hz), line.withTrimmedLeft(text_width(f, u8(o->cents)) + 20), J::centredLeft, false);
    }
    if (harp) g.setColour(colour(Token::muted).withMultipliedAlpha(faded)), g.setFont(font(1.17f)), g.drawText(u8(o->state).replaceCharacter('_', ' '), r, J::centredLeft, false);
}

// The pitch heard as a line and MIDI notes as bars, on semitone lanes. The view follows what was played, so
// that a low riff and a high line both fit.
void LiveView::draw_pitch(juce::Graphics& g, juce::Rectangle<float> box) {
    const float gutter = 44, h = box.getHeight();
    const double from = now - kSeconds;
    double lo = 1e9, hi = -1e9;
    const auto see = [&](double v) { lo = std::min(lo, v), hi = std::max(hi, v); };
    for (const auto& p : pitch) if (p.y) see(*p.y);
    for (const auto& [id, b] : bars) { see(b.note); for (const auto& [t, st] : b.bend) if (t > from) see(b.note + st); }
    if (lo > hi) lo = hi = centre;
    const double span = std::max(14.0, hi - lo + 4);
    centre += ((lo + hi) / 2 - centre) * .08, lo = centre - span / 2, hi = centre + span / 2;
    const auto y = [&](double v) { return box.getY() + float((hi - v) / (hi - lo)) * (h - 16) + 8; };
    const auto x = [&](double t) { return box.getX() + gutter + float((t - from) / kSeconds) * (box.getWidth() - gutter); };
    const float lane = (h - 16) / float(hi - lo);
    for (int n = int(std::ceil(lo)); n <= int(std::floor(hi)); ++n) {
        g.setColour(colour(n % 12 == 0 ? Token::grid_bar : Token::grid_beat)), g.fillRect(box.getX() + gutter, y(n), box.getWidth() - gutter, 1.0f);
        if (!black_key(n) && (lane >= 9 || n % 12 == 0)) put(g, note_name(n), {box.getX(), y(n) - 8, gutter - 8, 16}, 12, Token::muted, J::centredRight);
    }
    const float thick = std::max(6.0f, lane * .8f);
    for (const auto& [id, b] : bars) {
        const double end = b.off.value_or(now);
        const float start = x(std::max(b.on, from));
        const double straight = b.bend.empty() ? end : std::max(b.bend[0].first, from);
        g.setColour(colour(Token::stable).withAlpha(.55f)), g.fillRect(start, y(b.note) - thick / 2, x(straight) - start, thick);
        if (b.bend.empty()) continue;
        juce::Path p;
        for (std::size_t i = 0; i < b.bend.size(); ++i) {
            const auto [t, st] = b.bend[i];
            if (t < from && (i + 1 == b.bend.size() || b.bend[i + 1].first < from)) continue;
            const juce::Point<float> at(x(std::max(t, from)), y(b.note + st));
            p.isEmpty() ? p.startNewSubPath(at) : p.lineTo(at);
        }
        const juce::Point<float> last(x(end), y(b.note + b.bend.back().second));
        p.isEmpty() ? p.startNewSubPath(x(from), last.y) : void(), p.lineTo(last);
        g.setColour(colour(Token::bend).withAlpha(.55f)), g.strokePath(p, juce::PathStrokeType(thick, juce::PathStrokeType::curved));
    }
    for (std::size_t i = 1; i < pitch.size(); ++i) {
        const auto &a = pitch[i - 1], &b = pitch[i];
        if (a.y && b.y && b.t - a.t <= .1) g.setColour(state_colour(b.state)), g.drawLine(x(a.t), y(*a.y), x(b.t), y(*b.y), 3);
    }
}
void LiveView::draw_bends(juce::Graphics& g, juce::Rectangle<float> box) {
    const float gutter = 44;
    const auto y = [&](double c) { return box.getY() + float((kHighest - c) / (kHighest - kLowest)) * (box.getHeight() - 16) + 8; };
    const auto x = [&](double t) { return box.getX() + gutter + float((t - now + kSeconds) / kSeconds) * (box.getWidth() - gutter); };
    for (const auto& [c, name] : std::initializer_list<std::pair<int, const char*>>{{0, "Reed"}, {-50, "−½"}, {-100, "−1"}, {-150, "−1½"}, {-200, "−2"}}) {
        g.setColour(colour(c % 100 == 0 ? Token::grid_bar : Token::grid_beat));
        if (c % 100 == 0) g.fillRect(box.getX() + gutter, y(c), box.getWidth() - gutter, 1.0f); else dashed_line(g, box.getX() + gutter, y(c), box.getRight());
        put(g, name, {box.getX(), y(c) - 9, gutter - 8, 18}, 13, Token::muted, J::centredRight);
    }
    for (std::size_t i = 1; i < cents.size(); ++i) {
        const auto &a = cents[i - 1], &b = cents[i];
        if (a.y && b.y && b.t - a.t <= .1) g.setColour(state_colour(b.state)), g.drawLine(x(a.t), y(*a.y), x(b.t), y(*b.y), 3);
    }
    std::string last;
    for (const auto& p : cents) {  // the hole, where each note starts
        if (!p.hole.empty() && p.hole != last && p.y) put(g, p.hole, {x(p.t) + 4, y(*p.y) - 24, 40, 18}, 13, Token::text, J::bottomLeft);
        last = p.hole;
    }
}

// Held keys are filled, the note the microphone hears is outlined. While the Studio plays a part: the keys to
// play now with a bar along their top and a ring, the next ones with a dashed ring.
void LiveView::draw_keyboard(juce::Graphics& g, juce::Rectangle<float> box) {
    const float h = box.getHeight(), kw = box.getWidth() / 52;
    const auto rect = [&](int n) -> juce::Rectangle<float> {
        int white = 0;
        for (int k = kLow; k < n; ++k) white += !black_key(k);
        if (black_key(n)) return {box.getX() + float(white - 1) * kw + kw * .68f, box.getY(), kw * .64f, h * .62f};
        return {box.getX() + float(white) * kw, box.getY(), kw, h};
    };
    std::map<int, float> held;  // a key only the pedal holds at half strength
    for (const auto& k : keys) held[k.note] = float(k.velocity) / (k.sustained ? 2 : 1);
    for (const bool black : {false, true})
        for (int n = kLow; n <= kHigh; ++n) {
            if (black_key(n) != black) continue;
            const auto r = black ? rect(n) : rect(n).reduced(.5f, 0);
            const auto it = held.find(n);
            g.setColour(colour(black ? Token::key_black : Token::key_white));
            if (it == held.end() || it->second <= 0) g.fillRect(r);
            else g.setColour(colour(Token::stable).withAlpha(black ? .45f + .55f * it->second / 127 : .35f + .65f * it->second / 127)), g.fillRect(r);
            if (n % 12 == 0) put(g, "C" + std::to_string(n / 12 - 1), r.withTrimmedTop(h - 16), std::min(11.0f, kw * .8f), Token::app);
        }
    Expected due;
    if (const auto j = m.now ? m.now->jam_now() : std::nullopt; j && m.part && j->track_id == m.part->id && j->elapsed >= -2) {
        if (kind == "chords") {
            Notes notes;
            for (const auto& c : m.part->chords) for (const int p : chord_tones(c.root, c.quality)) { umds::Note n; n.pitch_midi = p, n.start_sec = c.start_sec, n.duration_sec = c.end_sec - c.start_sec, notes.push_back(std::make_shared<umds::Note>(std::move(n))); }
            due = expected_at(notes, j->song_time());
        } else due = expected_at(m.expected(), j->song_time());
    }
    const auto shown = [](int n) { return n >= kLow && n <= kHigh; };
    for (const int n : due.next) {
        if (!shown(n) || std::find(due.now.begin(), due.now.end(), n) != due.now.end()) continue;
        juce::Path p, d;
        const float dash[] = {4, 3};
        p.addRectangle(rect(n).reduced(2)), juce::PathStrokeType(2).createDashedStroke(d, p, dash, 2), g.setColour(colour(Token::muted)), g.fillPath(d);
    }
    for (const int n : due.now) if (shown(n)) {
        const auto r = rect(n).reduced(1, 0);
        g.setColour(colour(Token::select).withAlpha(.3f)), g.fillRect(r), g.setColour(colour(Token::select)), g.fillRect(r.withHeight(6)), g.drawRect(r, 2);
    }
    if (const auto& a = m.now ? m.now->input : std::nullopt; kind != "keyboard" && a && a->pitched)
        if (const int n = int(std::lround(a->midi)); shown(n)) g.setColour(colour(Token::stable)), g.drawRect(rect(n), 3);
}

// Each hole bends on the side whose reed is higher, by one semitone less than the gap between its reeds. The
// hole heard is lit, and so is the bend it reaches.
void LiveView::draw_harp(juce::Graphics& g, juce::Rectangle<float> box) {
    const float cw = box.getWidth() / 10, strip = 18, row = (box.getHeight() - 2 * strip - 22) / 2;
    const auto& a = m.now ? m.now->input : std::optional<Telemetry::Input>();
    const auto h = a && a->pitched ? a->harp : std::nullopt;
    const auto c = a ? lit(a->state) : juce::Colour();
    for (int hole = 1; hole <= 10; ++hole) {
        const float x = box.getX() + float(hole - 1) * cw;
        put(g, std::to_string(hole), {x, box.getY() + strip + row, cw, 22}, 13, Token::muted);
        for (const bool draw : {false, true}) {
            const int reed = harp_reed(key, hole, draw), depth = reed - harp_reed(key, hole, !draw) - 1;
            const bool on = h && h->hole == hole && h->draw == draw, open = on && h->bend == 0;
            const juce::Rectangle<float> r(x + 2, box.getY() + (draw ? strip + row + 22 : strip) + 2, cw - 4, row - 4);
            g.setColour(open ? c : colour(Token::raised)), g.fillRect(r);
            put(g, note_name(reed), r, std::min(15.0f, cw / 3.2f), open ? Token::app : Token::text);
            if (on && !open) g.setColour(c), g.drawRect(r.reduced(1), 2);
            const float y = box.getY() + (draw ? strip + 2 * row + 22 : 0) + strip / 2;
            for (int b = 1; b <= depth; ++b) {  // one per semitone
                const bool reached = on && -h->bend == b;
                const float bx = x + cw * float(b) / float(depth + 1), rad = reached ? 6 : 4;
                g.setColour(reached ? c : colour(Token::border)), g.fillEllipse(bx - rad, y - rad, 2 * rad, 2 * rad);
            }
        }
    }
}
// High E on top, as in tablature; the frets evenly spaced, so that the high ones stay readable.
void LiveView::draw_fretboard(juce::Graphics& g, juce::Rectangle<float> box) {
    const float nut = 30, foot = 18, pad = 14, fw = (box.getWidth() - nut) / kFrets, gap = (box.getHeight() - foot - 2 * pad) / 5;
    const auto sy = [&](float s) { return box.getY() + pad + s * gap; };
    const auto fx = [&](int f) { return box.getX() + (f == 0 ? nut / 2 : nut + (float(f) - .5f) * fw); };
    const auto dot = [&](float x, float y, float r) { g.fillEllipse(x - r, y - r, 2 * r, 2 * r); };
    const auto inlay = [](int f) { return f == 3 || f == 5 || f == 7 || f == 9 || f == 15 || f == 17 || f == 19; };
    g.setColour(colour(Token::raised));
    for (int f = 1; f <= kFrets; ++f) if (inlay(f)) dot(fx(f), sy(2.5f), 5);
    dot(fx(12), sy(1.5f), 5), dot(fx(12), sy(3.5f), 5);
    g.setColour(colour(Token::border));
    for (int f = 0; f <= kFrets; ++f) { const float x = box.getX() + nut + float(f) * fw; g.drawLine(x, sy(0), x, sy(5), f == 0 ? 4 : 1); }
    g.setColour(colour(Token::muted));
    for (int s = 0; s < 6; ++s) g.drawLine(box.getX() + nut, sy(float(s)), box.getRight(), sy(float(s)), 1 + float(s) * .35f);
    for (int f = 0; f <= kFrets; ++f) if (f == 0 || f == 12 || inlay(f)) put(g, std::to_string(f), {fx(f) - 15, box.getBottom() - foot, 30, foot}, 11, Token::muted);
    const auto& a = m.now ? m.now->input : std::optional<Telemetry::Input>();
    if (!a || !a->pitched) return;
    const int heard = int(std::lround(a->midi));
    const float r = std::min({11.0f, gap / 2 - 1, fw / 2 - 1});
    for (const auto& [s, f] : guitar_positions(heard)) {
        g.setColour(lit(a->state)), dot(fx(f), sy(float(s - 1)), r);
        put(g, pitch_class(heard), juce::Rectangle<float>(2 * r, 2 * r).withCentre({fx(f), sy(float(s - 1))}), std::round(r * .95f), Token::app, J::centred, true);
    }
}

// --- setup ---
SetupView::SetupView(Model& x) : m(x) { setViewedComponent(&all, false), setScrollBarsShown(true, false), setTitle("Setup"), setWantsKeyboardFocus(true); }
bool SetupView::keyPressed(const juce::KeyPress& k) {
    auto* a = Actions::the;
    if (!changing || !a || k.isKeyCode(juce::KeyPress::tabKey)) return false;
    if (k.isKeyCode(juce::KeyPress::escapeKey)) changing = 0;
    else if (a->set_key(changing, k)) changing = 0, warning.clear();
    else warning = key_text(k) + " is taken by " + a->name_of(a->taken(k, changing)) + ". Press another key.";
    refill();
    return true;
}
int SetupView::Columns::layout(int w, bool apply) {
    const int gap = 40, room = w - 48, n = std::max(1, (room + gap) / (320 + gap)), each = std::min(520, (room - gap * (n - 1)) / n);
    int y = 22, tall = 0, i = 0;
    for (auto& p : pieces) {
        if (i == n) i = 0, y += tall + gap, tall = 0;
        const int h = p->height_for(each);
        if (apply) place(*p, {24 + i * (each + gap), y, each, h});
        tall = std::max(tall, h), ++i;
    }
    return y + tall + 22;
}
void SetupView::resized() { juce::Viewport::resized(), all.setSize(getWidth() - 10, std::max(1, all.height_for(getWidth() - 10))), all.resized(); }
void SetupView::frame() {
    std::string s = m.kind + m.key + (m.playing ? "p" : "");
    if (m.now) {
        const auto& t = *m.now;
        const auto& c = t.calibration;
        s += c.state + c.source + c.error + c.device + std::to_string(c.ms) + std::to_string(c.beeps) + t.mic_port + t.output_port + t.input_choice + t.output_choice + std::to_string(t.mic) + std::to_string(t.outputs) + std::to_string(t.buffer)
            + std::to_string(t.limited) + std::to_string(m.first_start()) + (t.input ? std::to_string(int(std::clamp(t.input->rms_db + 60, 0., 60.) / 6)) : "") + std::to_string(t.muted) + std::to_string(t.dropped_audio) + std::to_string(t.dropped_midi);
        for (const auto* l : {&t.inputs, &t.outputs_found}) for (const auto& d : *l) s += d.name + std::to_string(d.ports.size());
    } else s += m.trouble();
    s += std::to_string(m.scanning_plugins()) + std::to_string(m.tracktion().getPluginManager().knownPluginList.getNumTypes()) + plugins::blocked(m.tracktion()).joinIntoString(";").toStdString();
    if (s != shown) shown = s, refill();
}

void SetupView::refill() {
    const auto column = [&](const char* title) -> Column& { auto& c = all.make<Column>(14); c.make<Text>(title, Token::text, 1.17f, true); return c; };
    struct Fact : Group {  // a name, and at a fixed place what it is
        int at = 114;
        int height_for(int w) override { return std::max(pieces[0]->height_for(at - 10), pieces[1]->height_for(w - at)); }
        void resized() override { const int w = getWidth() - at; pieces[0]->it().setBounds(0, 0, at - 10, getHeight()), pieces[1]->it().setBounds(at, 0, w, pieces[1]->height_for(w)); }
    };
    const auto named = [](Column& c, const std::string& name, std::unique_ptr<Piece> p, int at = 114) { auto& f = c.make<Fact>(); f.at = at, f.make<Text>(name, Token::muted), f.add(std::move(p)); };
    const auto says = [](std::vector<Run> r) { return std::make_unique<Text>(std::move(r)); };
    const auto hint = [](Column& c, const std::string& s) { c.make<Text>(s, Token::muted); };
    all.refill([&] {
        const auto t = m.now;
        const auto label = [&](const std::string& port) {  // the device, and the channel where it has several
            const auto dev = port_label(port);
            const auto at = std::find_if(t->inputs.begin(), t->inputs.end(), [&](const auto& d) { return d.name == dev; });
            auto ch = juce::String(port.size() > dev.size() ? port.substr(dev.size() + 1) : "").replace("capture_", "");
            if ((at == t->inputs.end() ? 2 : at->ports.size()) < 2) return dev;
            ch = ch == "FL" ? "left" : ch == "FR" ? "right" : ch == "MONO" ? "mono" : ch.startsWith("AUX") ? "channel " + juce::String(ch.substring(3).getIntValue() + 1) : ch;
            return dev + ", " + ch.toStdString();
        };
        const auto mic_select = [&] {  // the same list and setting in Welcome and in Audio and MIDI
            auto in = std::make_unique<Select>("Microphone");
            std::vector<std::pair<std::string, std::string>> o = {{"", "Automatic" + (t->mic && t->input_choice.empty() ? ": " + label(t->mic_port) : "")}};
            bool there = t->input_choice.empty();
            for (const auto& d : t->inputs) for (const auto& p : d.ports) o.emplace_back(p, label(p)), there |= p == t->input_choice;
            if (!there) o.emplace_back(t->input_choice, label(t->input_choice) + " (unplugged)");
            in->options(o, t->input_choice), in->setEnabled(!m.playing && t->calibration.state != "running"), in->on_choose = [this, out = t->output_choice](const std::string& v) { m.choose_audio(v, out); };
            return in;
        };
        const auto output_select = [&] {
            auto out = std::make_unique<Select>("Output");
            std::vector<std::pair<std::string, std::string>> o = {{"", "Automatic" + (t->outputs && t->output_choice.empty() ? ": " + port_label(t->output_port) : "")}};
            bool there = t->output_choice.empty();
            for (const auto& d : t->outputs_found) o.emplace_back(d.name, d.name), there |= d.name == t->output_choice;
            if (!there) o.emplace_back(t->output_choice, t->output_choice + " (unplugged)");
            out->options(o, t->output_choice), out->setEnabled(!m.playing), out->on_choose = [this, in = t->input_choice](const std::string& v) { m.choose_audio(in, v); };
            return out;
        };
        if (m.first_start()) {
            auto& c = column("Welcome");
            const auto step = [&](bool done, const std::string& what) { c.make<Text>((done ? "Done: " : "To do: ") + what, done ? Token::muted : Token::text); };
            const bool ready = t && t->calibration.state == "done";
            step(bool(t && t->mic), "Choose your microphone.");
            if (t) named(c, "Microphone", mic_select());
            step(bool(t && t->outputs), "Choose where you hear sound.");
            if (t) named(c, "Output", output_select());
            step(ready, "Measure the delay: hold the mic near the speaker, then press Calibrate.");
            c.make<Button>(t && t->calibration.state == "running" ? "Calibrating…" : "Calibrate", [this] { m.calibrate(); }, Button::primary).enabled(t && t->calibration.state != "running" && !m.playing);
            if (ready) {
                auto& r = c.make<Row>(10, true);
                r.make<Button>("Open a song", [this] { m.finish_welcome(), on_start ? on_start(false) : void(); }, Button::primary);
                r.make<Button>("New recording", [this] { m.finish_welcome(), on_start ? on_start(true) : void(); });
            } else
                c.make<Button>("Skip", [this] { m.finish_welcome(); });
        }
        {
            auto& c = column("Latency");
            const Telemetry::Calibration cal = t ? t->calibration : Telemetry::Calibration{};
            if (cal.state == "uncalibrated") hint(c, "Not calibrated yet.");
            else if (cal.state == "running") c.make<Text>(std::to_string(cal.beeps) + " of 5 beeps", Token::muted, 3, true);
            else if (cal.state == "failed") c.make<Text>(cal.error, Token::error);
            else {
                c.make<Text>(fixed(cal.ms, 1) + " ms", Token::text, 3, true);
                hint(c, (cal.source == "stored" ? "Round trip saved earlier for " + (cal.device.empty() ? "this setup" : port_label(cal.device)) + "." : "Round trip, " + std::to_string(cal.heard) + " of 5 beeps heard, spread " + fixed(cal.spread_ms, 1) + " ms.")
                            + " The driver reports " + fixed(cal.reported_ms, 1) + " ms.");
            }
            c.make<Button>(cal.state == "running" ? "Calibrating…" : cal.state == "done" ? "Calibrate again" : "Calibrate", [this] { m.calibrate(); }, Button::primary).enabled(t && cal.state != "running" && !m.playing);
            hint(c, "Hold the mic near the speaker or an earcup. The engine plays five short beeps and times how long each takes to come back. Timing scores need this once per audio setup; it is saved for that setup.");
        }
        {
            auto& c = column("Audio and MIDI");
            named(c, "Engine", says({t ? Run{"running"} : Run{m.trouble(), Token::error}}));
            if (t) {
                named(c, "Microphone", mic_select());
                if (!t->mic) named(c, "", says({{"not connected", Token::error}}));
                named(c, "Output", output_select());
                if (!t->outputs) named(c, "", says({{"not connected", Token::error}}));
                named(c, "Buffer", says({{std::to_string(t->buffer) + " samples, " + fixed(t->buffer / t->sample_rate * 1000, 1) + " ms"}}));
                named(c, "Output guard", says({t->muted ? Run{"muted: the mix went invalid", Token::error} : t->limited ? Run{"held " + std::to_string(t->limited) + " loud moments under full scale"} : Run{"nothing to catch so far"}}));
                std::vector<Run> lost = {{std::to_string(t->dropped_audio) + " audio, " + std::to_string(t->dropped_midi) + " MIDI"}};
                if (t->dropped_audio + t->dropped_midi > 0) lost.push_back({" (a busy machine; scores may suffer)", Token::muted});
                named(c, "Dropped", says(lost));
            }
            named(c, "Listening for", says({{std::string(profile(m.kind).label) + (m.kind == "harmonica" ? " in " + m.key : "") + ", from " + (profile(m.kind).midi ? "MIDI" : "the microphone")}}));
            hint(c, "The instrument above sets how the engine listens.");
        }
        {
            auto& c = column("Plugins");
            const int n = m.tracktion().getPluginManager().knownPluginList.getNumTypes();
            named(c, "Found", says({{std::to_string(n) + " VST3 and LV2"}}));
            c.make<Button>(m.scanning_plugins() ? "Scanning…" : "Scan for plugins", [this] { m.scan_plugins(); }, Button::primary).enabled(!m.scanning_plugins());
            hint(c, "Each plugin is opened in a process of its own. One that crashes or takes over 30 s is blocked, and later scans pass it over.");
            const auto blocked = plugins::blocked(m.tracktion());
            if (!blocked.isEmpty()) {
                c.make<Text>("Blocked", Token::text, 1, true);
                for (const auto& f : blocked) c.make<Text>(f.toStdString(), Token::muted);
                c.make<Button>("Clear the block list", [this] { plugins::unblock(m.tracktion()); });
            }
        }
        if (std::error_code e; std::filesystem::exists(helper::dir(), e)) {
            auto& c = column("Analysis");
            named(c, "Fetched", says({{helper::ready(helper::Part::models) ? "With the models" : helper::ready(helper::Part::small) ? "Without the models" : "Not finished"}}));
            c.make<Button>("Remove it", [this] { m.remove_helper(), refill(); });
            hint(c, "The Python part fetched for imports and scoring, in " + helper::dir().string() + ".");
        }
        {
            auto& c = column("Preferences");
            auto theme = std::make_unique<Select>("Theme");
            theme->options({{"0", "Dark"}, {"1", "High contrast"}}, high_contrast() ? "1" : "0");
            theme->on_choose = [this](const std::string& v) { set_high_contrast(v == "1"), m.prefs->setValue("highContrast", v == "1"), on_theme ? on_theme() : void(); };
            c.add(labelled("Theme", std::move(theme)));
            hint(c, "High contrast pushes text, lines and the grid further apart, for bright rooms or tired eyes.");
            auto size = std::make_unique<Value>("Interface size", Value::Range{.8, 1.5, .05, 1}, m.prefs->getDoubleValue("scale", 1), [](double v) { return std::to_string(std::lround(v * 100)) + "%"; },
                [](const std::string& s) { return juce::String(s).getDoubleValue() / 100; }, [this](double v) {
                    m.prefs->setValue("scale", v);
                    juce::Timer::callAfterDelay(300, [v, p = m.prefs.get()] { if (p->getDoubleValue("scale", 1) == v) juce::Desktop::getInstance().setGlobalScaleFactor(float(v)); });  // once the drag rests: it moves the control
                });
            c.add(labelled("Size", std::move(size)));
            auto stop = std::make_unique<Select>("When you stop");
            stop->options({{"0", "Go back to the start marker"}, {"1", "Stay where you stopped"}}, m.prefs->getBoolValue("stopInPlace") ? "1" : "0");
            stop->on_choose = [this](const std::string& v) { m.prefs->setValue("stopInPlace", v == "1"); };
            c.add(labelled("When you stop", std::move(stop)));
            auto hear = std::make_unique<Select>("Hear my keyboard");
            hear->options({{"1", "On"}, {"0", "Off"}}, m.prefs->getBoolValue("hearKeys", true) ? "1" : "0");
            hear->on_choose = [this](const std::string& v) { m.prefs->setValue("hearKeys", v == "1"), m.apply_keys(); };
            c.add(labelled("Hear my keyboard", std::move(hear)));
            auto update = std::make_unique<Select>("Look for a new version");
            update->options({{"1", "Once a day"}, {"0", "Never"}}, m.prefs->getBoolValue("updateCheck", true) ? "1" : "0");
            update->on_choose = [this](const std::string& v) { m.prefs->setValue("updateCheck", v == "1"); };
            c.add(labelled("New versions", std::move(update)));
            auto loud = std::make_unique<Value>("Keyboard volume", Value::Range{-30, 0, 1, -6}, m.prefs->getDoubleValue("keysDb", -6), [](double v) { return std::to_string(std::lround(v)) + " dB"; },
                [](const std::string& s) { return juce::String(s).getDoubleValue(); }, [this](double v) { m.prefs->setValue("keysDb", v), m.apply_keys(); });
            c.add(labelled("Keyboard volume", std::move(loud)));
        }
        auto& c = column("Keyboard shortcuts");
        auto& list = c.make<Column>(6);
        if (auto* a = Actions::the) {
            for (const auto& x : actions()) {
                auto& f = list.make<Fact>();
                f.at = 220, f.add(says({{x.name}}));
                const auto k = a->keys_of(x.id);
                if (changing == x.id) f.add(says({{"Press a key, or Esc", Token::muted}}));
                else {
                    auto b = std::make_unique<Button>(k.empty() ? "None" : k, [this, id = x.id] { changing = id, warning.clear(), refill(), grabKeyboardFocus(); }, Button::chip);
                    b->tip("Change the key"), f.add(std::move(b));
                }
            }
            if (!warning.empty()) c.make<Text>(warning, Token::error);
            c.make<Button>("Reset all keys", [this, a] { a->reset(), changing = 0, warning.clear(), refill(); });
        }
        for (const auto& [k, what] : std::initializer_list<std::pair<const char*, const char*>>{
                 {"[Ctrl wheel]", "zoom"}, {"[Shift wheel]", "scroll along the song"}, {"[Arrows]", "nudge notes; Shift for an octave"},
                 {"[Shift click, drag a box]", "select several notes"}, {"[Alt drag]", "copy notes, or place without snapping"}, {"[Double-click a lane]", "add a note, chord or section"}, {"[Double-click a number]", "reset it"}})
            { auto& f = list.make<Fact>(); f.at = 220, f.add(keyed(k)), f.add(says({{what}})); }
    });
    resized();
}

}  // namespace f0craft::desk
