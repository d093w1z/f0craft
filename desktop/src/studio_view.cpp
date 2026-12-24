#include "studio_view.hpp"

#include "live_view.hpp"

#include <algorithm>
#include <cmath>

namespace f0craft::desk {

namespace {
using J = juce::Justification;
constexpr double kOnTimeMs = 30;  // the report's, so that live and report agree

double ms() { return juce::Time::getMillisecondCounterHiRes(); }
std::string whole(double v) { return std::to_string(std::lround(v)); }
std::string percent(double c) { return whole(100 * c) + "%"; }
std::string signed_ms(double v) { return (v >= 0 ? "+" : "−") + whole(std::abs(v)) + " ms"; }
std::string capital(std::string s) { if (!s.empty()) s[0] = char(std::toupper(static_cast<unsigned char>(s[0]))); return s; }
std::string lower(const std::string& s) { return u8(s).toLowerCase().toStdString(); }
double typed(const std::string& s) { return juce::String(s).getDoubleValue(); }

void play_icon(juce::Graphics& g, juce::Rectangle<float> r, juce::Colour c) { juce::Path p; p.addTriangle(r.getX(), r.getY(), r.getRight(), r.getCentreY(), r.getX(), r.getBottom()); g.setColour(c), g.fillPath(p); }
void pause_icon(juce::Graphics& g, juce::Rectangle<float> r, juce::Colour c) { g.setColour(c), g.fillRect(r.withWidth(4)), g.fillRect(r.withLeft(r.getRight() - 4)); }
void bar_icon(juce::Graphics& g, juce::Rectangle<float> r, juce::Colour c, bool back) {  // to a bar line
    juce::Path p;
    if (back) p.addTriangle(r.getRight(), r.getY(), r.getRight(), r.getBottom(), r.getX() + 4, r.getCentreY()); else p.addTriangle(r.getX(), r.getY(), r.getX(), r.getBottom(), r.getRight() - 4, r.getCentreY());
    g.setColour(c), g.fillPath(p), g.fillRect(back ? r.withWidth(3) : r.withLeft(r.getRight() - 3));
}

struct PlayButton : Is<juce::Button> {
    PlayButton() : Is("Play") { setMouseClickGrabsKeyboardFocus(false), setMouseCursor(juce::MouseCursor::PointingHandCursor); }
    bool stop = false;
    int wanted_width() override { return 44; }
    int height_for(int) override { return 44; }
    void paintButton(juce::Graphics& g, bool over, bool down) override {
        const auto r = getLocalBounds().toFloat();
        auto c = colour(stop ? Token::text : isEnabled() ? Token::play : Token::border);
        if (!stop && isEnabled()) c = down ? pressed(c) : over ? hovered(c) : c;
        g.setColour(c), g.fillEllipse(r);
        if (stop) g.setColour(colour(Token::on_light)), g.fillRoundedRectangle(r.withSizeKeepingCentre(15, 15), 2);
        else play_icon(g, r.withSizeKeepingCentre(15, 20).translated(2, 0), colour(Token::on_light));
        if (hasKeyboardFocus(false) && !pointed()) g.setColour(colour(Token::select)), g.drawEllipse(r.reduced(1), 2);
    }
};
}  // namespace

// --- the transport ---------------------------------------------------------------------------------
// Play/Stop, moving, loop, click, count-in; the position; speed and the crossfader; what is heard, how near to
// the beat, and the level of the microphone.

struct Transport : juce::Component {
    explicit Transport(Model& x) : m(x) {
        bars = m.prefs->getBoolValue("bars", true);
        setTitle("Transport");
        for (auto* c : std::initializer_list<juce::Component*>{&buttons, &counter, &options, &heard}) addAndMakeVisible(c);
        counter.setMouseCursor(juce::MouseCursor::PointingHandCursor);
        make();
    }
    Model& m;
    Row buttons{8}, options{8};
    Value *clicks = nullptr, *speed = nullptr, *fade = nullptr;
    Button *slower = nullptr, *faster = nullptr;
    Text* tempo = nullptr;
    std::string made = "-", hint;  // what the controls were made for
    bool bars = true;
    std::vector<double> taps;

    // --- the position ---
    std::vector<int> bar_of;
    void use_beats() { bar_of.clear(); int bar = 0; for (const auto& b : beats()) { if (b.is_downbeat || !bar) ++bar; bar_of.push_back(bar); } }
    const std::vector<umds::Beat>& beats() const { static const std::vector<umds::Beat> none; return m.drill ? none : m.beats; }
    bool has_bars() const { return !beats().empty() || m.bpm() > 0; }
    bool show_bars() const { return bars && has_bars(); }
    std::string bar_at(double t) const {
        const auto& b = beats();
        if (!b.empty()) {
            const auto it = std::upper_bound(b.begin(), b.end(), t + 1e-3, [](double v, const umds::Beat& x) { return v < x.time_sec; });
            if (it == b.begin() || b.size() != bar_of.size()) return "1.1";
            const auto i = std::size_t(it - b.begin() - 1);
            return std::to_string(bar_of[i]) + "." + std::to_string(b[i].beat_number);
        }
        if (m.bpm() <= 0) return clock(t);
        const int n = int(std::floor(t / (60 / m.bpm()) + 1e-6));
        return std::to_string(n / 4 + 1) + "." + std::to_string(n % 4 + 1);
    }
    // 1:23 or 83 is time; 12 or 12.3 is bar and beat where the readout shows bars.
    void start_at(const juce::String& s) {
        double t = -1;
        if (s.containsChar(':')) t = s.upToFirstOccurrenceOf(":", false, false).getIntValue() * 60 + s.fromFirstOccurrenceOf(":", false, false).getDoubleValue();
        else if (s.isEmpty() || !s.containsOnly("0123456789.")) return;
        else if (show_bars()) {
            const int bar = s.getIntValue(), beat = s.containsChar('.') ? std::max(1, s.fromFirstOccurrenceOf(".", false, false).getIntValue()) : 1;
            if (!beats().empty()) { for (std::size_t i = 0; i < beats().size() && t < 0; ++i) if (bar_of[i] == bar && beats()[i].beat_number >= beat) t = beats()[i].time_sec; }
            else t = ((bar - 1) * 4 + beat - 1) * 60 / m.bpm();
        } else t = s.getDoubleValue();
        if (t >= 0) m.set_loop({t, m.loop.to > t ? m.loop.to : 0});
    }
    struct Counter : juce::Component, juce::SettableTooltipClient {
        explicit Counter(Transport& x) : t(x) { setTooltip("Click to show bar and beat, or time. Double-click to type where Play starts."); }
        Transport& t;
        std::string big, small, state;
        bool rec = false;
        std::unique_ptr<juce::TextEditor> field;
        void paint(juce::Graphics& g) override {
            auto r = getLocalBounds();
            g.setColour(colour(Token::border)), g.fillRect(r.removeFromLeft(1)), g.fillRect(r.removeFromRight(1));
            r = r.reduced(15, 2);
            if (!field) g.setColour(colour(Token::text)), g.setFont(font(2.6f, true)), g.drawText(u8(big), r.removeFromTop(31), J::centredLeft, false); else r.removeFromTop(31);
            g.setFont(font()), g.setColour(colour(Token::muted)), g.drawText(u8(small), r, J::centredLeft, false);
            if (state.empty()) return;
            r.removeFromLeft(int(text_width(font(), u8(small))) + 8);
            if (rec) g.setColour(colour(Token::record)), g.fillEllipse(r.removeFromLeft(13).toFloat().withSizeKeepingCentre(8, 8).translated(-2, 0));
            g.setColour(colour(rec ? Token::error : Token::text)), g.setFont(font(1, rec)), g.drawText(u8(state), r, J::centredLeft, false);
        }
        void mouseDown(const juce::MouseEvent&) override { t.bars = !t.bars, t.m.prefs->setValue("bars", t.bars); }
        void mouseDoubleClick(const juce::MouseEvent&) override {
            if (t.m.playing || t.m.drill || field) return;
            field = std::make_unique<juce::TextEditor>();
            addAndMakeVisible(*field), field->setBounds(12, 2, 104, 31), field->setFont(font(2.2f, true)), field->setIndents(4, 0);
            field->setText(u8(t.show_bars() ? t.bar_at(t.m.loop.from) : clock(t.m.loop.from)), false), field->selectAll(), field->grabKeyboardFocus();
            const auto done = [this](bool keep) { juce::MessageManager::callAsync([self = SafePointer<Counter>(this), keep] {
                if (!self || !self->field) return;
                const auto s = self->field->getText().trim();
                self->field.reset(), self->repaint();
                if (keep) self->t.start_at(s);
            }); };
            field->onReturnKey = field->onFocusLost = [done] { done(true); }, field->onEscapeKey = [done] { done(false); };
        }
    } counter{*this};

    // --- what is heard ---
    struct Heard : juce::Component, juce::SettableTooltipClient {
        explicit Heard(Model& x) : m(x) {}
        Model& m;
        std::string timing;
        Token timing_colour = Token::on;
        double level = -90;
        bool clipped = false, narrow = false;  // narrow: in one line
        juce::Rectangle<int> light;
        void paint(juce::Graphics& g) override {
            auto r = getLocalBounds();
            const auto& o = m.readout;
            const auto j = narrow ? J::centredLeft : J::centredRight;
            const std::string big = o ? o->big : "Nothing heard";
            const auto f = o ? font(2.6f, true) : font(1.17f);
            auto top = narrow ? r.removeFromLeft(int(text_width(f, u8(big))) + 16) : r.removeFromTop(31);
            g.setFont(f), g.setColour(o ? state_colour(o->state).withMultipliedAlpha(o->faded ? .45f : 1) : colour(Token::muted)), g.drawText(u8(big), top, j, false);
            const bool midi = profile(m.kind).midi;
            const auto armed = midi ? "MIDI in" : "Mic in";
            const int aw = int(text_width(font(), armed)) + 14, tw = timing.empty() ? 0 : int(text_width(font(1, true), u8(timing))) + 10, w = tw + aw + (midi ? 0 : 120);
            auto line = narrow ? r.removeFromLeft(w) : r.removeFromRight(std::min(w, r.getWidth()));
            if (tw) g.setFont(font(1, true)), g.setColour(colour(timing_colour)), g.drawText(u8(timing), line.removeFromLeft(tw), J::centredLeft, false);
            const auto a = line.removeFromLeft(aw).withSizeKeepingCentre(aw, 17).toFloat();
            g.setColour(colour(m.playing ? Token::record : Token::border_strong)), g.drawRoundedRectangle(a.reduced(.5f), 3, 1);
            g.setColour(colour(m.playing ? Token::text : Token::muted)), g.setFont(font()), g.drawText(armed, a, J::centred, false);
            light = {};
            if (midi) return;
            // −60 to 0 dB: green to −12, yellow to −3, red above; ticks at −48, −24, −12 and −6.
            line.removeFromLeft(10);
            const auto meter = line.removeFromLeft(90).withSizeKeepingCentre(90, 8);
            g.setColour(colour(Token::border)), g.fillRoundedRectangle(meter.toFloat(), 2);
            const int to = int(std::clamp((level + 60) / 60, 0.0, 1.0) * 90);
            for (const auto& [from, until, c] : std::initializer_list<std::tuple<int, int, Token>>{{0, 72, Token::meter_ok}, {72, 85, Token::meter_warn}, {85, 90, Token::meter_clip}})
                if (to > from) g.setColour(colour(c)), g.fillRect(meter.getX() + from, meter.getY(), std::min(to, until) - from, 8);
            g.setColour(colour(Token::app));
            for (const int x : {18, 54, 72, 81}) g.fillRect(meter.getX() + x, meter.getY(), 1, 8);
            light = line.removeFromLeft(20).withSizeKeepingCentre(10, 10);
            if (clipped) g.setColour(colour(Token::meter_clip)), g.fillEllipse(light.toFloat());
            g.setColour(colour(clipped ? Token::meter_clip : Token::border_strong)), g.drawEllipse(light.toFloat().reduced(.5f), 1);
        }
        void mouseDown(const juce::MouseEvent& e) override { if (light.expanded(5).contains(e.getPosition())) clipped = false, repaint(); }
        void mouseMove(const juce::MouseEvent& e) override {
            setTooltip(light.expanded(5).contains(e.getPosition()) ? clipped ? "The input clipped: turn the mic gain down. Click to clear." : "Lights when the input clips" : "Mic level: keep it in the green, touching yellow on loud notes");
        }
    } heard{m};

    // Early, on time or late for each note as it starts, against the part's note of that pitch nearest to it; in
    // played milliseconds, which is what the player feels.
    double last_at = -1, cand_at = 0;
    std::optional<int> cand;
    bool cand_timed = false, judged = true;
    void judge(int pitch, double at, double rate) {
        const umds::Note* near = nullptr;
        for (const auto& n : m.expected()) if (n->pitch_midi == pitch && std::abs(n->start_sec - at) < .4 && (!near || std::abs(n->start_sec - at) < std::abs(near->start_sec - at))) near = n.get();
        if (!near) return;
        const long off = std::lround((at - near->start_sec) * 1000 / rate);
        heard.timing = std::abs(off) <= long(kOnTimeMs) ? "On time" : off < 0 ? "Early " + std::to_string(-off) + " ms" : "Late " + std::to_string(off) + " ms";
        heard.timing_colour = std::abs(off) <= long(kOnTimeMs) ? Token::on : off < 0 ? Token::early : Token::late;
    }
    std::string seen;
    void frame() {
        const auto j = m.now ? m.now->jam_now() : std::nullopt;
        const double at = j ? j->song_time() : m.own() && m.project() ? m.project()->song_time() : m.loop.from;
        const bool b = show_bars();
        const auto big = b ? bar_at(at) : clock(at);
        const auto other = [&](double t) { return b ? clock(t) : bar_at(t); };
        const auto small = j ? other(at) + " of " + clock(j->to) : m.loop.to > 0 ? "loop " + clock(m.loop.from) + " to " + clock(m.loop.to) : other(m.loop.from);
        const bool rec = j && j->elapsed >= 0 && !j->finished;
        const double beat = j && j->bpm > 0 ? 60 / j->bpm : 0;
        const auto state = !j ? "" : j->elapsed < 0 ? beat > 0 ? "Count-in " + std::to_string(int(std::ceil(-j->elapsed / beat))) : "Starting" : j->finished ? "Finishing" : "Recording take" + (j->loop ? ", pass " + std::to_string(j->pass) : "");
        if (big != counter.big || small != counter.small || state != counter.state || rec != counter.rec) {
            counter.big = big, counter.small = small, counter.state = state, counter.rec = rec, counter.repaint();
        }
        const auto& a = m.now ? m.now->input : std::optional<Telemetry::Input>();
        if (!j) heard.timing.clear(), cand.reset(), judged = true;
        else {
            for (const auto& k : m.pressed) if (k.song_time) judge(k.note, *k.song_time, j->rate);
            if (a && a->at != last_at && !profile(m.kind).midi) {
                // A note is judged once the next report agrees, so that an attack heard an octave off doesn't count.
                const auto note = a->pitched ? std::optional(int(std::lround(a->midi))) : std::nullopt;
                if (note != cand) cand = note, cand_at = a->song_time.value_or(0), cand_timed = a->song_time.has_value(), judged = false;
                else if (!judged && note) { judged = true; if (cand_timed) judge(*note, cand_at, j->rate); }
            }
        }
        if (a) last_at = a->at;
        if (a && a->peak_db > -.5) heard.clipped = true;
        const double level = a ? std::round(a->rms_db * 2) / 2 : -90;
        const auto now = (m.readout ? m.readout->big + m.readout->state + (m.readout->faded ? "f" : "") : "") + heard.timing + (heard.clipped ? "c" : "") + std::to_string(level);
        if (now != seen) seen = now, heard.level = level, heard.repaint();
    }

    void make() {
        const bool drilled = m.drill.has_value(), recorded = m.song() && !m.song()->audio_path.empty(), still = m.loop.to > 0;
        hint = m.playing ? "" : m.blocked();
        std::string now;
        for (const bool b : {m.playing, drilled, recorded, still, m.loop.from > 0, m.repeat, m.click, m.count_in, m.click_bpm > 0, m.own_pace, m.can_jump(), m.kind == "chords", m.bpm() > 0, m.recording(), m.any_armed(), m.own()}) now += b ? '1' : '0';
        now += hint;
        use_beats();
        if (now != made) {  // a number being dragged stays as it is
            made = now;
            const auto tool = [](Group& to, const std::string& name, std::function<void()> f, const std::string& tip, bool on, bool enabled) { auto& b = to.make<Button>(name, std::move(f)); b.large = true, b.lit(on).enabled(enabled).tip(tip); };
            buttons.refill([&] {
                auto& play = buttons.make<PlayButton>();
                play.stop = m.playing, play.id = "Play", play.setEnabled(m.playing || hint.empty()), play.onClick = [this] { m.toggle(); };
                play.setTitle(m.playing ? "Stop" : drilled ? "Play the drill" : "Play"), play.setTooltip(u8(m.playing ? with_keys("Stop", cmd::play) : hint.empty() ? with_keys("Play", cmd::play) : hint));
                if (m.own()) {
                    auto& rec = buttons.make<Button>("Record", [this] { m.record(); });
                    rec.large = true, rec.lit(m.recording()).enabled(m.recording() || !m.playing).tip(with_keys(m.recording() ? "Stop recording" : "Record on the armed tracks", cmd::record));
                    if (m.recording()) rec.ink = Token::record;
                    if (m.any_armed() && !m.recording()) buttons.make<Text>("armed", Token::record);
                }
                clicks = nullptr;
                if (m.can_jump()) {
                    const std::string no = "A loop plays from its start: clear the loop first";
                    std::vector<std::unique_ptr<Button>> b;
                    const auto add = [&](const char* name, std::function<void()> f, bool on, const std::string& tip, auto icon) { b.push_back(std::make_unique<Button>("", std::move(f))); b.back()->id = name, b.back()->large = true, b.back()->icon = icon, b.back()->enabled(on).tip(tip).setTitle(name); };
                    add("Back a bar", [this] { m.jump(-1); }, !still, still ? no : "Back a bar", [](auto& g, auto r, auto c) { bar_icon(g, r, c, true); });
                    add("Pause", [this] { m.stop(true); }, m.playing && !still, still ? no : !m.playing ? "Nothing is playing" : "Stop here. Play goes on from this place; what you played is kept as a take.", pause_icon);
                    add("Forward a bar", [this] { m.jump(1); }, !still, still ? no : "Forward a bar", [](auto& g, auto r, auto c) { bar_icon(g, r, c, false); });
                    buttons.add(group(std::move(b)));
                }
                if (drilled) return;
                const bool idle = !m.playing;
                tool(buttons, "Loop", [this] { m.repeat = !m.repeat, m.changed(Model::kTransport); }, still ? with_keys("Repeat the loop until you stop", cmd::loop) :"Drag on the ruler to choose a stretch to loop", m.repeat, idle && still);
                tool(buttons, "Click", [this] { m.click = !m.click, m.changed(Model::kTransport); }, "Click on every beat while the song plays", m.click, idle && m.click_bpm > 0);
                tool(buttons, "Count-in", [this] { m.count_in = !m.count_in, m.prefs->setValue("countIn", m.count_in), m.changed(Model::kTransport); }, "One bar of clicks before the song starts", m.count_in, idle && m.click_bpm > 0);
                if (!m.click && !m.count_in && m.click_bpm > 0) return;
                auto t = std::make_unique<Row>(6, false);
                t->make<Text>(m.click_bpm > 0 ? "at" : "Tempo not known:", Token::muted);
                if (m.click_bpm > 0) {
                    clicks = &t->make<Value>("Speed of the clicks", Value::Range{20, 300, 1, m.bpm() > 0 ? std::round(m.bpm()) : 120}, m.click_bpm, [](double v) { return whole(v) + " BPM"; }, typed, [this](double v) { m.click_bpm = v; });
                    clicks->large = true, clicks->setEnabled(idle);
                }
                tool(*t, "Tap", [this] { tap(); }, "Tap the beat a few times to set the speed of the clicks. The song keeps its own: see Speed.", false, idle);
                buttons.add(std::move(t));
            });
            options.refill([&] {
                auto s = std::make_unique<Row>(4, false);
                s->make<Text>("Speed ", Token::muted);
                const auto step = [this, &s](const char* name, const char* sign, double by) { auto& b = s->make<Button>(sign, [this, by] { m.set_speed(std::clamp(std::round((m.speed + by) * 100) / 100, .5, 1.25)); }); b.large = true, b.id = name, b.tip(name); return &b; };
                slower = step("Slower", "−", -.05);
                speed = &s->make<Value>("Speed", Value::Range{.5, 1.25, .05, 1}, m.speed, percent, [](const std::string& x) { return typed(x) / 100; }, [this](double v) { m.set_speed(v); });
                speed->large = true, speed->min_width = 60;
                faster = step("Faster", "+", .05);
                tempo = m.bpm() > 0 ? &s->make<Text>("300 BPM", Token::muted) : nullptr;
                options.add(std::move(s));
                fade = nullptr;
                if (recorded && !drilled) {
                    auto f = std::make_unique<Row>(8, false);
                    f->make<Text>("Recording", Token::muted);
                    fade = &f->make<Value>("Crossfader, recording to part", Value::Range{0, 1, .01, .5}, m.fade, [](double v) { return whole(100 * (1 - v)) + " / " + whole(100 * v); },
                        [](const std::string& x) { return typed(u8(x).fromLastOccurrenceOf("/", false, false).toStdString()) / 100; }, [this](double v) { m.set_fade(v); });
                    fade->large = fade->fill = true, fade->min_width = 88;
                    f->make<Text>("Part", Token::muted);
                    options.add(std::move(f));
                }
                if (!drilled && m.kind != "chords") {
                    auto t = std::make_unique<Select>("Timing");
                    t->large = true, t->options({{"", "With the track"}, {"own", "At my own pace"}}, m.own_pace ? "own" : ""), t->setEnabled(!m.playing), t->on_choose = [this](const std::string& v) { m.own_pace = !v.empty(); };
                    options.add(labelled("Timing", std::move(t)));
                }
                if (!drilled && (m.loop.from > 0 || still)) tool(options, still ? "Clear loop" : "From the beginning", [this] { m.set_loop({}); }, "", false, !m.playing);
            });
        }
        if (clicks) clicks->set(m.click_bpm);
        speed->set(m.speed), slower->enabled(m.speed > .5), faster->enabled(m.speed < 1.25);
        if (fade) fade->set(m.fade);
        if (tempo) tempo->set(whole(m.bpm() * m.speed) + " BPM", Token::muted);
        resized(), repaint();
    }
    void tap() {  // the average gap of the last taps; afresh after two seconds' rest
        const double t = ms();
        if (!taps.empty() && t - taps.back() > 2000) taps.clear();
        taps.push_back(t);
        if (taps.size() > 6) taps.erase(taps.begin());
        if (taps.size() > 1) m.click_bpm = std::clamp(std::round(60000 * double(taps.size() - 1) / (taps.back() - taps.front())), 20.0, 300.0), m.changed(Model::kTransport);
    }

    // --- layout: one line where it fits; else the note heard goes below ---
    int lcd_width() const {  // of all it may say while it plays, so that nothing moves
        const auto& l = m.loop;
        const std::string longest = m.playing ? "00:00 of 00:00 Recording take" + std::string(m.repeat && l.to > 0 ? ", pass 10" : "") : l.to > 0 ? "loop " + clock(l.from) + " to " + clock(l.to) : "";
        return std::max(150, 52 + int(text_width(font(1, true), u8(longest))));
    }
    int lay(int w, bool apply) {
        const int gap = 22, heard_w = profile(m.kind).midi ? 150 : 230, lcd = lcd_width();
        w -= 36;
        const bool low = w < 1060;  // the window is narrow
        const int room = w - lcd - 2 * gap - (low ? 0 : heard_w + gap);
        const int want = buttons.wanted_width(), bw = std::clamp(want, 120, std::max(120, room * 55 / 100)), ow = room - bw;
        const int bh = buttons.height_for(bw), oh = options.height_for(ow), tall = std::max({bh, oh, 50});
        if (apply) {
            int x = 18;
            const auto place = [&](juce::Component& c, int cw, int h) { c.setBounds(x, 8 + (tall - h) / 2, cw, h), x += cw + gap; };
            place(buttons, bw, bh), place(counter, lcd, 50), place(options, ow, oh);
            heard.narrow = low;
            if (low) heard.setBounds(18, 8 + tall + 4, w, 34); else heard.setBounds(18 + w - heard_w, 8 + (tall - 50) / 2, heard_w, 50);
        }
        return tall + 17 + (low ? 38 : 0);
    }
    void resized() override { lay(getWidth(), true); }
    void paint(juce::Graphics& g) override {
        g.fillAll(colour(Token::app)), g.setColour(colour(Token::border)), g.fillRect(0, getHeight() - 1, getWidth(), 1);
        if (!hint.empty()) g.setColour(colour(Token::muted)), g.setFont(font(.92f)), g.drawText(u8(hint), 70, getHeight() - 15, 800, 13, J::centredLeft, false);
    }
};

// A drill's notation, large, with the note to play now lit as the click counts through it.
struct Drill : juce::Component {
    explicit Drill(Model& x) : m(x) { setInterceptsMouseClicks(false, false); }
    Model& m;
    int lit = -1;
    struct Word { juce::String s; juce::Rectangle<int> at; };
    std::vector<Word> words;
    int lay(int w) {
        words.clear();
        if (!m.drill) return 0;
        int x = 18, y = 28;
        for (const auto& s : juce::StringArray::fromTokens(u8(text(*m.drill, "notation")), " ", "")) {
            const int ww = int(text_width(font(2.5f, true), s)) + 2;
            if (x > 18 && x + ww > w - 18) x = 18, y += 42;
            words.push_back({s, {x, y, ww, 36}}), x += ww + 18;
        }
        return y + 48;
    }
    void resized() override { lay(getWidth()); }
    void frame() {
        const auto j = m.now ? m.now->jam_now() : std::nullopt;
        int now = -1;
        if (j && m.drill && m.part && j->kind == "drill") for (std::size_t i = 0; i < m.part->notes.size(); ++i) if (const auto& n = *m.part->notes[i]; j->elapsed >= n.start_sec && j->elapsed < n.start_sec + n.duration_sec) { now = int(i); break; }
        if (now != lit) lit = now, repaint();
    }
    void paint(juce::Graphics& g) override {
        if (!m.drill) return;
        g.fillAll(colour(Token::raised)), g.setColour(colour(Token::border)), g.fillRect(0, getHeight() - 1, getWidth(), 1);
        g.setColour(colour(Token::muted)), g.setFont(font()), g.drawText(u8(text(*m.drill, "title") + ", " + whole(number(*m.drill, "tempo_bpm")) + " BPM, one bar of clicks first"), 18, 8, getWidth() - 36, 18, J::centredLeft, false);
        g.setFont(font(2.5f, true));
        for (std::size_t i = 0; i < words.size(); ++i) {
            const bool now = int(i) == lit;
            g.setColour(colour(now ? Token::playhead : Token::muted)), g.drawText(words[i].s, words[i].at, J::centredLeft, false);
            if (now) g.setColour(colour(Token::select)), g.fillRect(words[i].at.withTrimmedTop(36).withHeight(4));
        }
    }
};

// --- the view ---------------------------------------------------------------------------------------

StudioView::StudioView(Model& x) : arrangement(x), tracks(x), m(x), transport(std::make_unique<Transport>(x)), drill(std::make_unique<Drill>(x)) {
    for (auto* c : std::initializer_list<juce::Component*>{transport.get(), &banner, drill.get(), &songs_scroll, &arrangement, &tracks, &page_scroll, &tabs, &dock_scroll}) addAndMakeVisible(c);
    tracks.on_open = [this] { arrangement.use_clip(tracks.open_clip()), resized(); };
    arrangement.on_close = [this] { tracks.open(nullptr); };
    m.open_roll = [this](te::MidiClip* c) { tracks.open(c); };
    head =&songs.make<Row>(8, false);
    find = &songs.make<Field>("Find a song", "", std::function<void(const std::string&)>{}, "Find a song");
    find->onTextChange = [this] { m.find = find->value(), make_songs(), songs_scroll.fit(); };
    list = &songs.make<Column>(1), facts = &songs.make<Column>(12);
    sides = &dock.make<Sides>(), sides->left = &sides->make<Column>(2), sides->right = &sides->make<Column>(12);
    coach = &dock.make<Column>(12), progress = &dock.make<Column>(10), mixer = &dock.make<MixerView>(), fit = &dock.make<Column>(10);
    changed(Model::kAll);
}
StudioView::~StudioView() = default;
const Import* StudioView::shown_import() const { for (const auto& i : m.imports) if (i.key == m.open_import) return &i; return nullptr; }

void StudioView::changed(int what) {
    using M = Model;
    arrangement.changed(what), tracks.changed(what);
    if (auto* p = m.own() ? const_cast<Project*>(m.project()) : nullptr; p != mixer_shown) mixer_shown = p, mixer->use(p);    if (what & (M::kTransport | M::kPart | M::kShell | M::kSongs)) transport->make(), make_banner();
    if (what & (M::kSongs | M::kPart | M::kTransport)) make_songs();
    if (what & (M::kSongs | M::kPart | M::kTransport)) make_facts();
    if (what & (M::kSongs | M::kPart)) make_page();
    if (what & (M::kDock | M::kPart | M::kTransport | M::kShell)) make_tabs(), make_takes(), make_detail(), make_coach(), make_progress(), make_fit();
    resized(), repaint();
}
void StudioView::frame() {
    transport->frame(), drill->frame(), arrangement.frame(), tracks.frame();
    if (mixer->isShowing()) mixer->frame();
    if (const auto* i = shown_import(); i && isShowing() && i->error.empty()) {
        const auto now = std::to_string(int((juce::Time::getCurrentTime() - i->started).inSeconds())) + std::to_string(i->progress());
        if (now != page_shown) page_shown = now, make_page(), page_scroll.fit();
    }
}

void StudioView::resized() {
    auto r = getLocalBounds();
    if (r.isEmpty()) return;
    transport->setBounds(r.removeFromTop(transport->lay(r.getWidth(), false)));
    banner.setVisible(!banner.pieces.empty());
    if (banner.isVisible()) banner.setBounds(r.removeFromTop(banner.height_for(r.getWidth() - 32) + 11).reduced(16, 5));
    drill->setVisible(m.drill.has_value());
    if (drill->isVisible()) drill->setBounds(r.removeFromTop(drill->lay(r.getWidth())));

    const auto* imp = shown_import();
    tabs.setVisible(!imp), dock_scroll.setVisible(!imp && m.dock_open);
    sides->setVisible(m.dock == Model::takes), coach->setVisible(m.dock == Model::coach), progress->setVisible(m.dock == Model::progress_tab), mixer->setVisible(m.dock == Model::mixer), fit->setVisible(m.dock == Model::fit);
    if (dock_scroll.isVisible()) {
        const int most = getHeight() * (m.dock == Model::takes ? 30 : 50) / 100;
        dock_scroll.setBounds(r.removeFromBottom(std::min(most, dock.height_for(r.getWidth())))), dock_scroll.fit();
    }
    if (tabs.isVisible()) tabs.setBounds(r.removeFromBottom(31).reduced(10, 0).withTrimmedTop(1));

    browser_w = m.browser_open ? 250 : 44;
    songs_scroll.setBounds(r.removeFromLeft(browser_w).withTrimmedRight(1)), songs_scroll.fit();
    const bool arranging = !imp && m.own() && m.project(), on_clip = arranging && tracks.open_clip(), studying = on_clip || (!arranging && !imp && m.song() && m.part);
    arrangement.setVisible(studying), tracks.setVisible(arranging && !on_clip), page_scroll.setVisible(!studying && !arranging);
    arrangement.setBounds(r), tracks.setBounds(r);
    const int pw = std::min(560, r.getWidth() * 9 / 10), ph = std::min(page.height_for(pw), r.getHeight() - 48);
    page_scroll.setBounds(imp ? r.withTrimmedTop(48).withSizeKeepingCentre(pw + 10, r.getHeight() - 48) : r.withSizeKeepingCentre(pw + 10, std::max(40, ph + 4))), page_scroll.fit();
}
void StudioView::paint(juce::Graphics& g) {
    g.fillAll(colour(Token::app));
    const auto line = [&](juce::Rectangle<int> r) { g.setColour(colour(Token::border)), g.fillRect(r); };
    if (banner.isVisible()) g.setColour(colour(Token::raised)), g.fillRect(banner.getBounds().withX(0).withWidth(getWidth()).expanded(0, 5)), line({0, banner.getBottom() + 5, getWidth(), 1});
    const auto b = songs_scroll.getBounds();
    g.setColour(colour(Token::panel)), g.fillRect(b), line({b.getRight(), b.getY(), 1, b.getHeight()});
    if (!tabs.isVisible()) return;
    g.setColour(colour(Token::raised)), g.fillRect(0, tabs.getY(), getWidth(), 30), line({0, tabs.getY() - 1, getWidth(), 1}), line({0, tabs.getBottom(), getWidth(), 1});
    g.setColour(colour(Token::panel)), g.fillRect(dock_scroll.isVisible() ? dock_scroll.getBounds().withTrimmedTop(1) : juce::Rectangle<int>());
}
void StudioView::paintOverChildren(juce::Graphics& g) {
    if (!dropping) return;
    g.fillAll(colour(Token::app).withAlpha(.85f));
    juce::Path p, d;
    const float dash[] = {8, 6};
    p.addRectangle(getLocalBounds().toFloat().reduced(8)), juce::PathStrokeType(2).createDashedStroke(d, p, dash, 2), g.setColour(colour(Token::select)), g.fillPath(d);
    g.setColour(colour(Token::text)), g.setFont(font(1.5f, true));
    g.drawText(u8(std::string("Drop to import") + (m.song() ? ". A MIDI file adds its parts to the open song." : "")), getLocalBounds(), J::centred, false);
}
void StudioView::Sides::resized() {
    const int a = one(getWidth()), b = getWidth() - a - 24;
    place(*left, {0, 0, a, left->height_for(a)}), place(*right, {a + 24, 0, b, right->height_for(b)});
}
void StudioView::filesDropped(const juce::StringArray& files, int, int) {
    dropping = false, repaint();
    for (const auto& f : files) m.import_file(juce::File(f));
}

void StudioView::make_banner() {
    banner.refill([&] {
        const bool chords = m.kind == "chords" && m.part && (m.drill || m.part->chords.empty());
        const auto& s = !m.message.empty() ? m.message : !m.preparing.empty() ? m.preparing : "";
        if (!s.empty()) banner.make<Text>(s, m.message.empty() ? Token::muted : Token::error);
        else if (chords) banner.make<Text>(m.drill ? "This drill is single notes: choose a single-note instrument to play it." : "This song has no chords to score you against. Press Edit, then double-click the Chords lane to add them.", Token::muted);
        if (m.message.empty() && !m.preparing.empty()) banner.make<Button>("Cancel", [this] { m.stop_preparing(); });
    });
}

// --- the songs ---
void StudioView::make_songs() {
    const bool open = m.browser_open, idle = !m.playing;
    head->refill([&] {
        auto toggle = std::make_unique<Button>(open ? "‹" : "›", [this] { m.browser_open = !m.browser_open, m.changed(Model::kAll); });
        toggle->tip(open ? "Hide the song list" : "Show the song list").id = "browser";
        if (!open) return head->add(std::move(toggle)), void();
        const auto tab = [this](const char* label, bool projects) {
            head->make<Button>(label, [this, projects] { projects_tab = projects, m.changed(Model::kSongs); }, Button::tab).lit(projects_tab == projects);
        };
        tab("Songs", false), tab("Projects", true), head->make<Space>();
        if (projects_tab) {
            head->make<Button>("+ New project", [this] { m.new_project(); }).enabled(idle).tip("A project of your own, with tracks you add (Ctrl N)");
            head->make<Button>("New recording", [this] { m.new_recording(); }).enabled(idle).tip("Play, and it is written down: the sound and its notes, with the click at the tempo set on the transport (Ctrl Shift N)");
        }
        else head->make<Button>("+ Import a song", [this] { m.choose_file(); }).enabled(idle).tip("Import a recording, a MIDI file, a MusicXML score or an .f0c file. Or drop files anywhere in the Studio.");
        head->add(std::move(toggle));
    });
    songs.pieces[0]->it().setVisible(true);
    find->setVisible(open && m.songs.size() > 7), list->setVisible(open), facts->setVisible(open);
    list->refill([&] {
        if (!open) {
            return;
        }
        if (projects_tab) {
            auto& r = list->make<Row>(8, false);
            r.make<Button>("Open…", [this] { m.choose_project(); }).enabled(idle), r.make<Button>("Save", [this] { m.save_project(); }).enabled(m.own()), r.make<Space>();
            if (m.own() && m.project()) {
                const auto us = m.project()->undo_steps(), rs = m.project()->redo_steps();
                auto& u = list->make<Row>(8, false);
                u.make<Button>("Undo", [this] { m.undo_project(); }).enabled(idle && !us.isEmpty()).tip(us.isEmpty() ? "Nothing to undo" : with_keys("Undo: " + us[0].toStdString(), cmd::undo));
                u.make<Button>("Redo", [this] { m.redo_project(); }).enabled(idle && !rs.isEmpty()).tip(rs.isEmpty() ? "Nothing to redo" : with_keys("Redo: " + rs[0].toStdString(), cmd::redo));
                u.make<Space>();
                const auto step = [&](const std::string& what, bool now, bool undone, std::function<void()> f) { auto& b = list->make<Button>(what, std::move(f), Button::plain); b.left = b.grow = true, b.ink = undone ? Token::muted : Token::text, b.keys = now ? "now" : ""; b.enabled(idle); };
                if (!us.isEmpty() || !rs.isEmpty()) {
                    step("As opened", us.isEmpty(), false, [this, k = us.size()] { m.undo_project(k); });
                    for (int i = std::min(us.size(), 12) - 1; i >= 0; --i) step(us[i].toStdString(), i == 0, false, [this, i] { m.undo_project(i); });
                    for (int i = 0; i < std::min(rs.size(), 8); ++i) step(rs[i].toStdString(), false, true, [this, i] { m.redo_project(i + 1); });
                }
            }
            const auto here_folder = m.own() && m.project() ? m.project()->folder() : juce::File();
            if (m.own() && here_folder == juce::File())
                list->make<ListRow>(std::vector<Run>{{"Untitled", Token::text, true}, {"Not saved yet", Token::muted}}, true, [] {});
            for (const auto& f : m.recent()) {
                const bool here = f == here_folder;
                auto& p = list->make<ListRow>(std::vector<Run>{{f.getFileName().toStdString(), Token::text, true}, {here && m.unsaved() ? "Open, not saved" : here ? "Open" : f.getParentDirectory().getFileName().toStdString(), Token::muted}}, here, [this, f] { m.open_project(f); });
                const auto rename = [this, f] { if (m.ask_name) m.ask_name("Rename the project", f.getFileName().toStdString(), [this, f](std::string n) { m.rename_project(f, n); }); };
                p.setEnabled(idle), p.more = rename, p.id = f.getFullPathName().toStdString();
                p.menu = [this, f, here, rename] {
                    open_menu({{"Open", "", [this, f] { m.open_project(f); }, m.playing || here}, {"Save as…", "", [this] { if (m.ask_name) m.ask_name("Save the project as", m.project_title(), [this](std::string n) { m.save_project_as(n); }); }, !here},
                               {"Rename…", "", rename, m.playing}, {}, {"Remove, to the bin", "", [this, f] { m.remove_project(f); }, m.playing}});
                };
            }
            if (m.recent().empty() && !m.own()) list->make<Text>("No projects yet. Press New project, or make one from a song, in its menu.", Token::muted);
            return;
        }
        if (!m.library_error.empty()) return list->make<Text>(m.library_error, Token::error), void();
        if (!m.away.empty()) list->make<Text>(m.away + " You can play the songs opened before; takes are kept and scored later.", Token::error);
        for (const auto& i : m.imports) {
            auto& r = list->make<ListRow>(std::vector<Run>{{i.filename, Token::text, true}, {i.status(), i.error.empty() ? Token::muted : Token::error}}, i.key == m.open_import, [this, k = i.key] { m.open_import = k, m.changed(Model::kSongs | Model::kPart); });
            r.setEnabled(idle), r.progress = i.error.empty() ? i.progress() : -1;
        }
        const auto wanted = lower(u8(m.find).trim().toStdString());
        for (const auto& s : m.songs) {
            if (!wanted.empty() && lower(s.title + " " + s.artist).find(wanted) == std::string::npos) continue;
            std::string about = s.key;
            if (s.bpm > 0) about += (about.empty() ? "" : ", ") + whole(s.bpm) + " BPM";
            about += (about.empty() ? "" : ", ") + std::string(!s.audio_path.empty() ? "recording" : s.source_type == "musicxml" ? "score" : "MIDI");
            const bool here = m.open_import.empty() && s.id == m.song_id;
            auto& r = list->make<ListRow>(std::vector<Run>{{s.title, Token::text, true}, {about, Token::muted}}, here, [this, id = s.id] { m.open_song(id); });
            const auto edit = [this, s] { if (on_edit) on_edit({true, s.id, s.title, ""}); };
            r.setEnabled(idle), r.more = edit, r.id = s.id;
            r.menu = [this, s, here, edit] {
                open_menu({{"Open", "", [this, s] { m.open_song(s.id); }, m.playing || here}, {"Rename or remove…", "", edit, m.playing}, {"Make a project from this song", "", [this, s] { m.project_from_song(s.id); }, m.playing}, {},{"Export all parts as MIDI", "", [this, s] { m.export_midi(s.title, {}, 0, 0, s.id); }},
                           {"Export this part…", keys_of(cmd::export_song), [] { if (Actions::the) Actions::the->manager.invokeDirectly(cmd::export_song, false); }, !here || m.playing}});
            };
        }
        if (m.songs_read && m.songs.empty() && m.imports.empty()) {
            list->make<Text>("No songs yet. Drop a recording, a MIDI file or a MusicXML score anywhere here, or start with a short tune.", Token::muted);
            list->make<Button>("Add the demo song", [this] { m.import_demo(); }, Button::primary_small);
        }
    });
}
// What the analysis found for the song, each with how sure it was: estimates, not facts.
void StudioView::make_facts() {
    facts->refill([&] {
        const auto* s = m.song();
        if (!s || !m.doc || !m.browser_open) return;
        struct Fact : Group {
            int height_for(int w) override { return std::max(18, pieces[1]->height_for(w - 66)); }
            void resized() override { pieces[0]->it().setBounds(0, 0, 60, 18), pieces[1]->it().setBounds(66, 0, getWidth() - 66, pieces[1]->height_for(getWidth() - 66)); }
        };
        auto& c = facts->make<Column>(6);
        const bool found = m.doc->doc.metadata.source_type == "audio_file";
        const auto fact = [&](const char* name, const std::string& what, double conf = -1, const std::string& more = {}) {
            auto& f = c.make<Fact>();
            std::vector<Run> r = {{what}};
            if (found && conf >= 0) r.push_back({" " + percent(conf) + " sure" + more, Token::muted});
            f.make<Text>(name, Token::muted), f.make<Text>(std::move(r));
        };
        const auto& a = m.doc->doc.global_analysis;
        fact("Length", clock(m.doc->doc.metadata.duration_sec));
        if (a.key) fact("Key", a.key->root + " " + a.key->mode, a.key->confidence);
        if (a.tempo) {
            std::string other;
            for (const auto& t : a.tempo->alternatives) if (whole(t.bpm) != whole(a.tempo->bpm)) other += (other.empty() ? ", or " : " or ") + whole(t.bpm);
            fact("Tempo", whole(a.tempo->bpm) + " BPM", a.tempo->confidence, other);
        }
        if (a.time_signature) fact("Meter", std::to_string(a.time_signature->numerator) + "/" + std::to_string(a.time_signature->denominator), a.time_signature->confidence);
        if (m.part) fact("Found", std::to_string(m.part->chords.size()) + " chords, " + std::to_string(m.part->sections.size()) + " sections");
        if (!m.parts().empty()) {
            auto& e = facts->make<Row>(8, true);
            e.make<Text>("Export as MIDI", Token::muted);
            e.make<Button>("All parts", [this] { m.export_midi("All parts"); }).tip("A MIDI file of the notes, tempo, meter, sections and chord symbols, for a DAW or notation program");
            if (!m.track_id.empty() && !m.drill) e.make<Button>("This part", [this] { m.export_midi("This part", m.track_id); });
        }
        if (s->audio_path.empty() && !m.drill) {
            facts->make<Text>("No recording: Play plays the part with a simple synth. A backing track to use instead (optional)", Token::muted);
            facts->make<Field>("Backing track", m.backing, [this](const std::string& v) { m.backing = v; }, "/home/you/music/song.flac").setEnabled(!m.playing);
        }
    });
}

// --- an import, or what to do first ---
void StudioView::make_page() {
    struct Stage : Plain {
        Stage(std::string n, int s) : name(std::move(n)), state(s) {}
        std::string name;
        int state;  // 0 later, 1 now, 2 done, 3 failed
        int height_for(int) override { return 18; }
        void paint(juce::Graphics& g) override {
            auto r = getLocalBounds().toFloat();
            const auto dot = r.removeFromLeft(10).withSizeKeepingCentre(10, 10);
            g.setColour(colour(state == 0 ? Token::border_strong : state == 3 ? Token::error : Token::text));
            if (state > 1) g.fillEllipse(dot); else g.drawEllipse(dot.reduced(1), 2);
            g.setColour(colour(state == 0 ? Token::muted : state == 3 ? Token::error : Token::text)), g.setFont(font(1, state == 1)), g.drawText(u8(name), r.withTrimmedLeft(10), J::centredLeft, false);
        }
    };
    page.refill([&] {
        if (const auto* i = shown_import()) {
            const bool failed = !i->error.empty();
            page.make<Text>(i->filename, Token::text, 2, true);
            page.make<Text>(failed ? "This file could not be imported." : "Analysing, " + clock((juce::Time::getCurrentTime() - i->started).inSeconds()) + " so far. You can work on other songs meanwhile; this one opens when it is ready.", Token::muted);
            if (!failed) page.make<Meter>(i->progress(), 8);
            auto& l = page.make<Column>(8);
            l.make<Stage>("Uploading the file", !i->job.is_null() ? 2 : failed ? 3 : 1);
            int at = -1;
            for (std::size_t k = 0; k < kStages.size(); ++k) if (kStages[k].first == text(i->job, "stage")) at = int(k);
            for (int k = 0; k < int(kStages.size()); ++k) l.make<Stage>(kStages[std::size_t(k)].second, at < 0 || k > at ? 0 : k < at ? 2 : failed ? 3 : 1);
            if (failed) page.make<Text>(i->error, Token::error), page.make<Button>("Close", [this, k = i->key] { m.close_import(k); });
            else if (!i->job.is_null()) page.make<Button>(i->cancelling ? "Cancelling…" : "Cancel the import", [this, k = i->key] { m.cancel_import(k); }).enabled(!i->cancelling);
            return;
        }
        const auto centred = [&](const std::string& s, Token c, float size = 1, bool bold = false) { page.make<Text>(std::vector<Run>{{s, c, bold}}, size, J::centredTop); };
        if (m.song()) return centred(m.doc ? "This song has no part with notes to study." : "Opening the song…", Token::text);
        centred("Choose a song to study and play along with", Token::text, 1.17f, true);
        centred("Import a recording and it is separated into parts, transcribed, and given chords, sections and a tempo. MIDI and .f0c files are read as they are. Drop files anywhere here.", Token::muted);
        if (!m.songs_read || !m.songs.empty()) centred("Pick one from the list on the left.", Token::muted);
        if (m.songs_read && m.songs.empty()) {
            auto& r = page.make<Row>(10, true);
            r.make<Space>(), r.make<Button>("Add the demo song", [this] { m.import_demo(); }, Button::primary), r.make<Text>("An eight-bar tune with a melody and a bass line.", Token::muted), r.make<Space>();
        }
        centred("Press Ctrl K for every command.", Token::muted);
    });
}

// --- below: takes, coach, progress ---
void StudioView::make_tabs() {
    tabs.refill([&] {
        const auto tab = [&](Model::Dock d, const std::string& name) { auto& b = tabs.make<Button>(name, [this, d] { m.dock = d, m.dock_open = true, m.changed(Model::kDock); }, Button::tab); b.lit(m.dock == d), b.id = std::to_string(d); };
        tab(Model::takes, "Takes" + (m.history.empty() ? "" : " (" + std::to_string(m.history.size()) + ")")), tab(Model::coach, "Coach"), tab(Model::progress_tab, "Progress");
        if (m.own()) tab(Model::mixer, "Mixer");
        else tab(Model::fit, "Fit to my instrument");
        tabs.make<Space>();
        tabs.make<Button>(m.dock_open ? "Hide" : "Show", [this] { m.dock_open = !m.dock_open, m.changed(Model::kDock); }).id = "dock";
    });
}
void StudioView::make_takes() {
    auto& l = *sides->left;
    l.refill([&] {
        for (const auto& w : m.waiting) {
            auto& c = l.make<Column>(1, juce::BorderSize<int>(5, 10, 5, 10));
            c.make<Text>(w.label, Token::text, 1, true), c.make<Text>(w.detail, w.state == "scoring" ? Token::muted : Token::error);
        }
        for (const auto& h : m.history) {
            const auto id = text(h, "session_id"), label = m.label_of(h);
            auto& r = l.make<ListRow>(std::vector<Run>{{label, Token::text, true}, {m.how_of(h), Token::muted}}, id == m.selected, [this, id] { m.select_take(id); });
            const auto edit = [this, e = Editing{false, id, text(h, "title"), m.plain_label(h)}] { if (!m.playing && on_edit) on_edit(e); };
            r.id = id, r.score = whole(number(h, "composite_score")), r.more = edit, r.menu = [this, id, edit] { open_menu({{"Show how it went", "", [this, id] { m.select_take(id); }}, {"Rename or remove…", "", edit, m.playing}}); };
        }
        if (m.waiting.empty() && m.history.empty()) l.make<Text>("Your takes appear here. Press Play or Space, play along, and each take is scored when the song ends or you stop.", Token::muted);
    });
}
void StudioView::make_detail() {
    auto& c = *sides->right;
    c.refill([&] {
        const auto* row = m.row();
        const auto it = m.reports.find(m.selected);
        if (!row || it == m.reports.end()) return c.make<Text>(m.selected.empty() ? "Choose a take to see how it went." : "Loading…", Token::muted), void();
        const json& r = it->second;
        const json none = json::object();
        const auto in = [&](const json& j, const char* k) -> const json& { const auto x = j.find(k); return x != j.end() && x->is_object() ? *x : none; };
        const auto has = [](const json& j, const char* k) { const auto x = j.find(k); return x != j.end() && x->is_number(); };
        const json &s = in(r, "summary"), &into = in(s, "intonation"), &timing = in(s, "timing_ms");
        const bool chords = text(r, "instrument") == "chords", audio = text(r, "instrument") != "midi";
        c.make<Text>(std::vector<Run>{{m.label_of(*row), Token::text, true}, {"  " + m.how_of(*row), Token::muted}}, 1.08f);
        auto& top = c.make<Row>(36, true);
        const auto fact = [&](const char* name, const std::string& v, const std::string& more, float size = 1.3f) { auto& f = top.make<Column>(0); f.make<Text>(name, Token::muted), f.make<Text>(v, Token::text, size, size > 2); if (!more.empty()) f.make<Text>(more, Token::muted); };
        fact("Score", whole(number(s, "composite_score")), "", 2.4f);
        fact(chords ? "Chords" : "Notes", whole(number(s, "matched")) + " of " + whole(number(s, "reference_notes")), whole(number(s, "missed")) + " missed, " + whole(number(s, "extra")) + " extra");
        const double mean = number(timing, "mean");
        if (!has(timing, "mean")) fact("Timing", "none", "");
        else fact("Timing", signed_ms(mean), std::abs(mean) < (chords ? 50 : 15) ? "on the beat" : mean > 0 ? "late on average" : "early on average");  // chord changes are heard in 43 ms steps
        if (chords) fact("On the right chord", percent(number(s, "note_accuracy")), "of the time");
        if (audio && !into.empty()) fact("Pitch", has(into, "steady_rms_cents") ? "±" + whole(number(into, "steady_rms_cents")) + " ¢" : "none", has(into, "bent_rms_cents") ? "bends ±" + whole(number(into, "bent_rms_cents")) + " ¢" : "average error");

        struct One { Mark mark; std::string what; };
        auto notes = std::make_shared<std::vector<One>>();
        std::map<int, std::pair<int, int>> passes;
        if (r.contains("notes") && r["notes"].is_array()) for (const auto& n : r["notes"]) {
            const auto id = text(n, "ref_note_id"), symbol = text(n, "symbol"), heard = text(n, "heard");
            const bool missed = text(n, "status") == "missed", timed = has(n, "timing_offset_ms");
            const auto cut = id.find('#');
            auto& p = passes[cut == std::string::npos ? 1 : std::atoi(id.c_str() + cut + 1)];
            ++p.second, p.first += text(n, "status") == "matched";
            if (notes->size() == 400) continue;
            std::string how;
            if (!symbol.empty()) how = missed ? heard.empty() ? "missed" : "missed, heard " + pretty_chord(heard) : (timed ? signed_ms(number(n, "timing_offset_ms")) + ", " : "") + "right for " + percent(number(n, "share")) + (n.contains("exact") && n["exact"] == false ? ", heard as " + pretty_chord(heard) : "");
            else how = missed ? "missed" : signed_ms(number(n, "timing_offset_ms")) + (has(n, "cents_error") ? ", " + whole(number(n, "cents_error")) + " ¢" : "");
            notes->push_back({desk::mark_of(n), (symbol.empty() ? note_name(int(number(n, "pitch_midi"))) : pretty_chord(symbol)) + " at " + juce::String(number(n, "ref_start_sec"), 1).toStdString() + " s: " + how});
        }
        if (passes.size() > 1) { std::string p; for (const auto& [k, v] : passes) p += (p.empty() ? "Pass " : ". Pass ") + std::to_string(k) + ": " + std::to_string(v.first) + " of " + std::to_string(v.second); c.make<Text>(p + ".", Token::muted); }
        const auto per_line = [](int w) { return std::max(1, (w + 3) / 15); };
        auto& strip = c.make<Custom>(100, [notes, per_line](int w) { return std::max(0, (int(notes->size()) + per_line(w) - 1) / per_line(w) * 23 - 3); }, [notes, per_line](juce::Graphics& g, juce::Rectangle<int> b) {
            for (int i = 0; i < int(notes->size()); ++i) draw_mark(g, juce::Rectangle<int>(i % per_line(b.getWidth()) * 15, i / per_line(b.getWidth()) * 23, 12, 20).toFloat(), (*notes)[std::size_t(i)].mark);
        });
        strip.hover = [notes, per_line, &strip](juce::Point<int> p) { const int i = p.y / 23 * per_line(strip.getWidth()) + p.x / 15; strip.setTooltip(p.x >= 0 && i >= 0 && i < int(notes->size()) ? u8((*notes)[std::size_t(i)].what) : juce::String()); };
        auto l = marks_legend();
        l->make<Text>(std::string("The same marks are drawn on the ") + (chords ? "chord lane" : "part") + " above.", Token::muted);
        c.add(std::move(l));
    });
}
void StudioView::make_coach() {
    auto& c = *coach;
    c.refill([&] {
        const auto* row = m.row();
        const auto& p = profile(m.kind);
        if (m.own()) return c.make<Text>("The coach is for songs of the library. Takes of a project are scored, without drills.", Token::muted), void();
        if (!row) return c.make<Text>("Choose a take of the song, and the coach writes drills for the notes you missed, checked against your " + lower(p.label) + " before you see them.", Token::muted), void();
        const auto report = m.reports.find(m.selected);
        if (m.kind == "chords" || (report != m.reports.end() && text(report->second, "instrument") == "chords")) return c.make<Text>("The coach writes single-note drills. Choose a take played with a single-note instrument.", Token::muted), void();
        if (Model::is_drill(text(*row, "reference_track_id"))) return c.make<Text>("This is a drill take. Choose a take of the song for new drills.", Token::muted), void();
        c.make<Text>("Drills for " + m.label_of(*row), Token::text, 1.08f, true);
        const auto it = m.lessons.find(m.selected);
        const json lesson = it == m.lessons.end() ? json() : it->second;
        const auto inst = lesson.is_object() && lesson.contains("instrument") && lesson["instrument"].is_object() ? lesson["instrument"] : json::object();
        const bool writing = lesson == "writing", mine = lesson.is_object() && text(inst, "kind") == m.kind && (m.kind != "harmonica" || text(inst, "key") == m.key);
        if (!writing && !mine) {
            auto& r = c.make<Row>(12, true);
            r.add(labelled("Difficulty", std::make_unique<Value>("Difficulty", Value::Range{1, 5, 1, 2}, m.difficulty, [](double v) { return whole(v) + " of 5"; }, typed, [this](double v) { m.difficulty = v; })));
            r.make<Button>("Write " + lower(p.label) + " drills", [this] { m.write_lesson(); }, Button::primary_small);
            if (lesson.is_string()) r.make<Text>(lesson.get<std::string>(), Token::error);
        }
        if (writing) c.make<Text>("Writing drills. The local model takes about a minute.", Token::muted);
        if (!lesson.is_object()) return;
        const auto wide = [&](Group& to, const std::string& s, Token k = Token::text, float size = 1, bool bold = false) { to.make<Text>(s, k, size, bold).max_width = 620; };
        wide(c, text(lesson, "feedback"));
        const auto drills = lesson.contains("drills") && lesson["drills"].is_array() ? lesson["drills"] : json::array();
        if (drills.empty()) c.make<Text>("No drill passed the check. Ask again.", Token::error);
        int i = 0;
        for (const auto& d : drills) {
            const bool here = m.drill && text(d["track"], "track_id") == text((*m.drill)["track"], "track_id");
            auto& one = c.make<Column>(6, juce::BorderSize<int>(2, 18, 2, 0));
            one.make<Text>(std::vector<Run>{{std::to_string(++i) + ". " + text(d, "title"), Token::text, true}, {"  at " + whole(number(d, "tempo_bpm")) + " BPM", Token::muted}}, 1.04f);
            wide(one, u8(text(d, "notation")).replace(" ", "   ").toStdString(), Token::text, 2, true), wide(one, text(d, "instructions"), Token::muted);
            one.make<Button>(here ? "Loaded in the studio" : "Practise this drill", [this, d] { m.practise(d); }, here ? Button::tool : Button::primary_small).enabled(!m.playing);
        }
        const double rejected = lesson.contains("verification") ? number(lesson["verification"], "drills_rejected") : 0;
        c.make<Text>("Each " + (text(inst, "notation").empty() ? "note name" : text(inst, "notation")) + " was checked against the instrument before it was shown" + (rejected > 0 ? "; " + whole(rejected) + " drill failed and was left out" : "") + ".", Token::muted);
    });
}

// The scores of the song's takes, oldest first. Drills are in the table, but don't move the level.
void StudioView::make_fit() {
    auto& c = *fit;
    c.refill([&] {
        c.make<Text>("Fit to my instrument", Token::text, 1.08f, true);
        if (m.own() || m.drill || !m.doc) return c.make<Text>(m.own() ? "This is for songs of the library." : m.drill ? "A drill is written for your instrument already." : "Choose a song.", Token::muted), void();
        const bool harp = m.kind == "harmonica", dirty = arrangement.dirty(), free = !dirty && (!m.playing || !m.hearing.empty());
        const auto octs = [](int n) { return n == 1 ? std::string("an octave") : std::to_string(n) + " octaves"; };
        const auto octave_of = [this](const std::string& id) { const auto it = m.octaves.find(id); return it == m.octaves.end() ? 0 : it->second; };
        c.make<Text>("On your " + (harp && m.layout == "chromatic" ? std::string("chromatic harmonica") : lower(profile(m.kind).label)) + (harp ? " in " + pretty_chord(m.key) : "")
                     + (harp && m.layout == "overblow" ? ", with overblows" : "") + ". The roll, the tab, the chords, the sound and the score follow.", Token::muted);
        if (harp) {
            auto& l = c.make<Row>(6, true);
            for (const auto& [id, name] : kHarpLayouts)
                l.make<Button>(name, [this, id = std::string(id)] { m.set_layout(id); }, Button::chip).lit(m.layout == id).enabled(free);
        }
        if (dirty) c.make<Text>("Save or discard your edits to move the song.", Token::error);
        const auto stepper = [&](Row& r, const std::string& label, int v, int lo, int hi, std::function<void(int)> set) {
            r.make<Button>("−", [set, v] { set(v - 1); }).enabled(free && v > lo).tip("Lower");
            r.make<Text>(label);
            r.make<Button>("+", [set, v] { set(v + 1); }).enabled(free && v < hi).tip("Higher");
        };
        const umds::Track* shown = nullptr;
        for (const auto* t : m.parts()) {
            const auto id = t->track_id;
            const int o = octave_of(id), n = unplayable(pitches_of(*t, m.shift(id)), m.kind, m.key, m.layout);
            if (id == m.track_id) shown = t;
            auto& r = c.make<Row>(8, false);
            const bool on = m.hearing == id;
            auto& b = r.make<Button>("", [this, id] { m.hear(id); });
            b.icon = [on](juce::Graphics& g, juce::Rectangle<float> x, juce::Colour k) { const auto s = x.withSizeKeepingCentre(10, 12); if (on) pause_icon(g, s, k); else play_icon(g, s, k); };
            b.tip(on ? "Stop" : "Hear this part as moved").enabled(on || (!m.playing && m.now));
            r.make<Text>(std::vector<Run>{{Model::part_name(*t), Token::text, id == m.track_id}, {n ? "  " + std::to_string(n) + (n == 1 ? " note" : " notes") + " out of reach" : "  all playable", n ? Token::error : Token::muted}});
            r.make<Space>();
            stepper(r, o == 0 ? "As written" : (o > 0 ? "Up " : "Down ") + octs(std::abs(o)), o, -kMaxOctave, kMaxOctave, [this, id](int v) { auto x = m.octaves; x[id] = v; m.set_fit(m.steps, x); });
        }
        auto& song = c.make<Row>(8, false);
        song.make<Text>("The whole song", Token::text, 1, true), song.make<Space>();
        const int s = m.steps;
        stepper(song, s == 0 ? "In its key" : (s > 0 ? "Up " : "Down ") + std::to_string(std::abs(s)) + (std::abs(s) == 1 ? " half step" : " half steps"), s, -6, 6, [this](int v) { m.set_fit(v, m.octaves); });
        if (harp && shown) {
            c.make<Text>("Each harmonica for " + Model::part_name(*shown) + ": notes out of reach, and bends", Token::muted);
            auto& w = c.make<Row>(6, true);
            for (const auto* k : kHarpKeys) {
                auto p = pitches_of(*shown, m.steps);
                const int o = best_octave(p, "harmonica", k, m.layout);
                for (int& x : p) x += 12 * o;
                const int out = unplayable(p, "harmonica", k, m.layout), bent = bends(p, k, m.layout);
                const std::string bent_text = m.layout == "chromatic" ? "" : std::to_string(bent) + (bent == 1 ? " bend" : " bends");
                auto& x = w.make<Button>(pretty_chord(k) + ": " + (out ? std::to_string(out) + " out" + (bent_text.empty() ? "" : ", ") : bent_text.empty() ? "all in reach" : "") + bent_text,
                                         [this, k = std::string(k), o, id = shown->track_id] { auto x = m.octaves; x[id] = o; m.set_instrument("harmonica", k), m.set_fit(m.steps, x); }, Button::chip);
                x.lit(k == m.key).enabled(free).tip("Play it on a " + pretty_chord(k) + " harmonica");
            }
        }
        if (m.kind == "guitar") {
            const auto& k = m.doc->doc.global_analysis.key;
            const auto capo = k ? capo_for(k->root, k->mode, s) : std::nullopt;
            c.make<Text>(!capo ? "The song's key isn't known, so there is no capo to suggest." : capo->first == 0 ? "No capo: it plays with " + pretty_chord(capo->second) + " chord shapes."
                                                                                                             : "Capo on fret " + std::to_string(capo->first) + ", with " + pretty_chord(capo->second) + " chord shapes.", Token::muted);
        }
        const auto best = suggest(m.doc->doc, m.track_id, m.steps, m.kind, m.key, m.layout);
        std::string what;
        for (const auto* t : m.parts())
            if (const int o = std::clamp(best.octaves.contains(t->track_id) ? best.octaves.at(t->track_id) : 0, -kMaxOctave, kMaxOctave); o != octave_of(t->track_id))
                what += (what.empty() ? "" : ", ") + Model::part_name(*t) + (o == 0 ? " as written" : (o > 0 ? " up " : " down ") + octs(std::abs(o)));
        if (best.harp != m.key) what += (what.empty() ? "" : ", ") + std::string("a ") + pretty_chord(best.harp) + " harmonica";
        auto& r = c.make<Row>(8, true);
        r.make<Button>("Use the suggestion", [this] { m.use_suggestion(); }, Button::primary_small).enabled(free && !what.empty());
        r.make<Button>("Reset", [this] { m.set_fit(0, {}); }).enabled(free && (m.steps || !m.octaves.empty())).tip("Back to the song as written");
        r.make<Text>(what.empty() ? "This is the suggestion." : "Suggested: " + what + ".", Token::muted);
    });
}
void StudioView::make_progress() {
    auto& c = *progress;
    c.refill([&] {
        if (!m.song()) return c.make<Text>("Choose a song to see its history.", Token::muted), void();
        if (!m.progress.is_object() || !m.progress.contains("sessions")) return;
        const json& p = m.progress;
        const json level = p.value("difficulty", json::object());
        struct Take { double score; std::string when, what; std::optional<int> moved; };
        auto takes = std::make_shared<std::vector<Take>>();
        for (const auto& s : p["sessions"]) if (!s.value("drill", false)) {
            const double rate = number(s, "playback_rate", 1);
            takes->push_back({number(s, "composite_score"), when(text(s, "created_at"), true), percent(number(s, "note_accuracy")) + " of notes" + (rate != 1 ? ", at " + percent(rate) + " speed" : ""), {}});
        }
        if (level.contains("moves")) for (const auto& mv : level["moves"]) if (const auto i = mv.at(0).get<std::size_t>(); i < takes->size()) (*takes)[i].moved = mv.at(1).get<int>();
        const int n = int(takes->size());
        auto& stats = c.make<Row>(28, true);
        const auto stat = [&](const std::string& big, const std::string& rest) { stats.make<Text>(std::vector<Run>{{big, Token::text, true, 1.8f}, {" " + rest, Token::muted}}); };
        stat("Level " + whole(number(level, "level", 2)), "of 5");
        if (p.contains("best") && p["best"].is_number()) stat(whole(number(p, "best")), "best");
        if (p.contains("recent_mean") && p["recent_mean"].is_number()) stat(whole(number(p, "recent_mean")), "average of the last " + std::to_string(std::min(5, n)));
        c.make<Text>(n ? "Drills are written at this level. " + capital(text(level, "next")) + "; three under 50 move it down." : "Play the song to start your history. Three takes at 85 or above move drills up a level.", Token::muted);

        if (n) {
            struct Chart : Plain {
                std::shared_ptr<std::vector<Take>> takes;
                int hover = -1;
                int height_for(int w) override { return std::min(w, 760) * 190 / 640; }
                float W() const { return float(std::min(getWidth(), 760)); }
                float x(int i) const { const float room = W() - 46; return 34 + (takes->size() < 2 ? room / 2 : float(i) / float(takes->size() - 1) * room); }
                float y(double v) const { return 14 + float(1 - v / 100) * float(getHeight() - 38); }
                void mouseMove(const juce::MouseEvent& e) override {
                    int best = -1;
                    if (e.x < W()) for (int i = 0; i < int(takes->size()); ++i) if (best < 0 || std::abs(x(i) - float(e.x)) < std::abs(x(best) - float(e.x))) best = i;
                    if (best != hover) hover = best, repaint();
                }
                void mouseExit(const juce::MouseEvent&) override { hover = -1, repaint(); }
                void paint(juce::Graphics& g) override {
                    const float right = W() - 12, bottom = float(getHeight()) - 24;
                    const auto label = [&](const std::string& s, float at, float mid, J j) { g.setColour(colour(Token::muted)), g.setFont(font(11 / kRem)), g.drawText(u8(s), juce::Rectangle<float>(120, 14).withCentre({at, mid}), j, false); };
                    for (const int v : {0, 50, 85, 100}) {
                        g.setColour(colour(v == 50 || v == 85 ? Token::border_strong : Token::grid_beat));
                        const float d[] = {4, 5};
                        if (v == 50 || v == 85) g.drawDashedLine({34, y(v), right, y(v)}, d, 2, 1); else g.fillRect(34.0f, y(v), right - 34, 1.0f);
                        label(std::to_string(v), 28 - 60, y(v), J::centredRight);
                    }
                    label("level up", right - 60, y(85) + 9, J::centredRight), label("level down", right - 60, y(50) + 9, J::centredRight);
                    label("Take 1", 34 + 60, bottom + 14, J::centredLeft);
                    if (takes->size() > 1) label("Take " + std::to_string(takes->size()), right - 60, bottom + 14, J::centredRight);
                    if (hover >= 0) g.setColour(colour(Token::muted)), g.fillRect(x(hover), 14.0f, 1.0f, bottom - 14);
                    juce::Path line;
                    for (int i = 0; i < int(takes->size()); ++i) i ? line.lineTo(x(i), y((*takes)[std::size_t(i)].score)) : line.startNewSubPath(x(i), y((*takes)[std::size_t(i)].score));
                    g.setColour(colour(Token::text)), g.strokePath(line, juce::PathStrokeType(2, juce::PathStrokeType::curved));
                    for (int i = 0; i < int(takes->size()); ++i) {
                        const auto& t = (*takes)[std::size_t(i)];
                        const float r = i == hover ? 6 : 4;
                        const auto dot = juce::Rectangle<float>(2 * r, 2 * r).withCentre({x(i), y(t.score)});
                        g.setColour(colour(Token::panel)), g.fillEllipse(dot.expanded(2)), g.setColour(colour(Token::text)), g.fillEllipse(dot);
                        if (t.moved) g.setFont(font(11 / kRem)), g.drawText("level " + juce::String(*t.moved), juce::Rectangle<float>(60, 14).withCentre({x(i), y(t.score) - 15}), J::centred, false);
                    }
                    if (hover < 0) return;
                    const auto& t = (*takes)[std::size_t(hover)];
                    const auto top = "Take " + std::to_string(hover + 1) + ", " + t.when;
                    const float w = std::max(text_width(font(), u8(top)), text_width(font(), u8(t.what))) + 22;
                    const auto tip = juce::Rectangle<float>(w, 62).withCentre({std::clamp(x(hover), w / 2, std::max(w / 2, W() - w / 2)), t.score > 50 ? y(t.score) + 46 : y(t.score) - 46}).constrainedWithin(getLocalBounds().toFloat());
                    g.setColour(colour(Token::app)), g.fillRoundedRectangle(tip, 4), g.setColour(colour(Token::border)), g.drawRoundedRectangle(tip.reduced(.5f), 4, 1);
                    auto in = tip.reduced(10, 6);
                    g.setColour(colour(Token::text)), g.setFont(font(1.3f, true)), g.drawText(whole(t.score), in.removeFromTop(18), J::centredLeft, false);
                    g.setColour(colour(Token::muted)), g.setFont(font()), g.drawText(u8(top), in.removeFromTop(16), J::centredLeft, false), g.drawText(u8(t.what), in, J::centredLeft, false);
                }
            };
            c.make<Chart>().takes = takes;
        }
        if (p["sessions"].empty()) return;
        c.make<Button>(table ? "Hide the table" : "Show as a table", [this] { table = !table, m.changed(Model::kDock); }, Button::plain).id = "table";
        if (!table) return;
        std::vector<std::array<std::string, 6>> rows = {{"When", "What", "Score", "Notes", "Timing", "Speed"}};
        for (auto s = p["sessions"].rbegin(); s != p["sessions"].rend(); ++s)
            rows.push_back({when(text(*s, "created_at"), true), s->value("drill", false) ? "Drill" : "Take", whole(number(*s, "composite_score")), percent(number(*s, "note_accuracy")), whole(number(*s, "timing_error_ms")) + " ms", percent(number(*s, "playback_rate", 1))});
        const int tall = int(rows.size()) * 22;
        c.make<Custom>(500, [tall](int) { return tall; }, [rows](juce::Graphics& g, juce::Rectangle<int>) {
            static constexpr int at[] = {0, 160, 220, 280, 340, 410};
            g.setFont(font());
            for (std::size_t i = 0; i < rows.size(); ++i) for (std::size_t k = 0; k < 6; ++k) g.setColour(colour(i ? Token::text : Token::muted)), g.drawText(u8(rows[i][k]), at[k], int(i) * 22, 150, 22, J::centredLeft, false);
        });
    });
}

}  // namespace f0craft::desk
