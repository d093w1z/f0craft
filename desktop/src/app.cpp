// F0Craft's window: the library on the left, the transport on top, every part of the song as a lane, and
// the chosen part as a piano roll with the pitch you sing or play drawn over it.
#include "heard.hpp"
#include "studio.hpp"

#include <juce_audio_utils/juce_audio_utils.h>

#include <deque>

using namespace f0craft;
using namespace f0craft::desk;
using juce::Colour;

namespace {

const Colour kApp(0xff0f1013), kPanel(0xff1c1d21), kLane(0xff24262b), kBlackRow(0xff1a1b1f), kRaised(0xff2c2e34), kBar(0xff4a4d55), kBeat(0xff2e3036), kText(0xffeceef2),
    kMuted(0xffa4a8b2), kSelect(0xff5aa2f0), kHeard(0xffdcab34), kPlay(0xff57c25c);
const Colour kParts[] = {Colour(0xffe8605c), Colour(0xff4cb7a5), Colour(0xff9b7be0), Colour(0xff5f9fe8), Colour(0xffd274a8), Colour(0xff8fbf4d), Colour(0xffd98a4e), Colour(0xff6fb7d6)};
Colour part_colour(std::size_t i) { return kParts[i % std::size(kParts)]; }
juce::Font font(float size, bool bold = false) { return juce::Font(juce::FontOptions(size, bold ? juce::Font::bold : juce::Font::plain)); }

// What the drawing needs of a note. Read from the edit when it changes, not for every frame.
struct Drawn { double from, to; int pitch; float sure; };
struct Lane { juce::String name; std::vector<Drawn> notes; double longest = 0; int lo = 60, hi = 72; };

struct View {  // what both timelines show
    double left = 0, pps = 80;  // song seconds at the left edge; pixels per song second
    float x(double sec) const { return float((sec - left) * pps); }
    double t(float px) const { return px / pps + left; }
};

constexpr int kHead = 150;

// Notes of one lane between two places, as rectangles of three strengths: the surer, the stronger.
void draw_notes(juce::Graphics& g, const Lane& l, const View& v, juce::Rectangle<int> at, float row, int top_pitch, Colour c) {
    const double from = v.t(0), to = v.t(float(at.getWidth()));
    juce::RectangleList<float> strong, middle, weak;
    auto it = std::lower_bound(l.notes.begin(), l.notes.end(), from - l.longest, [](const Drawn& n, double t) { return n.from < t; });
    float last_x = -10, last_y = -10;
    for (; it != l.notes.end() && it->from < to; ++it) {
        if (it->to < from) continue;
        const float x = v.x(it->from), w = std::max(1.5f, float((it->to - it->from) * v.pps) - 1), y = float(top_pitch - it->pitch) * row;
        if (w < 2 && y == last_y && x - last_x < 1) continue;  // far out, many fall on one pixel
        last_x = x, last_y = y;
        (it->sure > 0.66f ? strong : it->sure > 0.33f ? middle : weak).addWithoutMerging({float(at.getX()) + x, float(at.getY()) + y, w, std::max(1.5f, row - 1)});
    }
    g.setColour(c), g.fillRectList(strong);
    g.setColour(c.withAlpha(0.7f)), g.fillRectList(middle);
    g.setColour(c.withAlpha(0.45f)), g.fillRectList(weak);
}

class Timeline : public juce::Component {
public:
    Timeline(Studio& s, View& v) : studio(s), view(v) { setOpaque(true); }
    std::vector<Lane> lanes;
    std::size_t chosen = 0;
    struct Sung { double at; float midi; };
    std::deque<Sung> sung;
    std::function<void()> on_view;
    double paint_ms = 0, worst_ms = 0;
    int paints = 0;

    void read_notes() {
        lanes.clear(), sung.clear();
        for (const auto& p : studio.parts) {
            Lane l{.name = p.name, .notes = {}};
            for (const auto* n : p.clip->getSequence().getNotes()) {
                const double a = n->getStartBeat().inBeats() * 60 / studio.bpm, d = n->getLengthBeats().inBeats() * 60 / studio.bpm;
                l.notes.push_back({a, a + d, n->getNoteNumber(), float(n->state.getProperty("f0_confidence", 1.0))});
                l.longest = std::max(l.longest, d);
            }
            std::sort(l.notes.begin(), l.notes.end(), [](const auto& a, const auto& b) { return a.from < b.from; });
            if (!l.notes.empty()) {
                const auto [lo, hi] = std::minmax_element(l.notes.begin(), l.notes.end(), [](const auto& a, const auto& b) { return a.pitch < b.pitch; });
                l.lo = lo->pitch, l.hi = hi->pitch;
            }
            lanes.push_back(std::move(l));
        }
        chosen = 0;
        for (std::size_t i = 1; i < lanes.size(); ++i)
            if (studio.parts[i].clip->state["f0_role"].toString() == "melody") { chosen = i; break; }
        fit_rows(), repaint();
    }
    int lane_height() const { return juce::jlimit(14, 48, (getHeight() / 2 - kRuler) / std::max(1, int(lanes.size()))); }
    int roll_top() const { return kRuler + lane_height() * int(lanes.size()) + 6; }

    void paint(juce::Graphics& g) override {
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        g.fillAll(kApp);
        const int w = getWidth(), lh = lane_height();
        {
            juce::Graphics::ScopedSaveState keep(g);
            g.reduceClipRegion(kHead, 0, w - kHead, getHeight());
            for (std::size_t i = 0; i < lanes.size(); ++i) {
                const juce::Rectangle<int> r(kHead, kRuler + int(i) * lh, w - kHead, lh - 1);
                g.setColour(i == chosen ? kRaised : kLane), g.fillRect(r);
                const auto& l = lanes[i];
                draw_notes(g, l, view, r.reduced(0, 2), float(lh - 5) / float(std::max(8, l.hi - l.lo + 1)), l.hi, part_colour(i));
            }
            paint_roll(g);
            paint_bars(g);
            if (chosen < lanes.size()) {
                const juce::Rectangle<int> r(kHead, roll_top(), w - kHead, getHeight() - roll_top());
                g.reduceClipRegion(r);
                draw_notes(g, lanes[chosen], view, r, row, top_pitch, part_colour(chosen));
                juce::Path line;  // what you sing or play
                double before = -1;
                for (const auto& s : sung) {
                    const juce::Point<float> p(float(kHead) + view.x(s.at), float(r.getY()) + (float(top_pitch) + 0.5f - s.midi) * row);
                    if (before < 0 || s.at < before || s.at - before > 0.06) line.startNewSubPath(p); else line.lineTo(p);
                    before = s.at;
                }
                g.setColour(kHeard), g.strokePath(line, juce::PathStrokeType(3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            }
        }
        paint_heads(g);
        const float x = float(kHead) + view.x(studio.song_time());
        if (x >= kHead) g.setColour(juce::Colours::white), g.fillRect(x - 1, 0.0f, 2.0f, float(getHeight()));
        const double took = juce::Time::getMillisecondCounterHiRes() - t0;
        paint_ms += took, worst_ms = std::max(worst_ms, took), ++paints;
    }
    void resized() override { fit_rows(); }
    void mouseDown(const juce::MouseEvent& e) override {
        const int i = (e.y - kRuler) / lane_height();
        if (e.y >= kRuler && i < int(lanes.size())) {
            chosen = std::size_t(i);
            if (e.x < kHead && e.x > kHead - 34) {
                auto& t = *studio.parts[chosen].track;
                t.setMute(!t.isMuted(false));
            }
            fit_rows();
        }
        if (e.x >= kHead) studio.go_to(std::max(0.0, view.t(float(e.x - kHead))));
        repaint();
    }
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& d) override {
        if (e.mods.isCtrlDown()) {
            const float px = float(e.x - kHead);
            const double t = view.t(px);
            view.pps = juce::jlimit(1.0, 800.0, view.pps * std::exp(d.deltaY * 1.5));
            view.left = std::max(0.0, t - px / view.pps);
        } else if (e.mods.isShiftDown() || d.deltaX != 0) {
            view.left = juce::jlimit(0.0, std::max(0.0, studio.length() - 1), view.left - (d.deltaX != 0 ? d.deltaX : d.deltaY) * 300 / view.pps);
        } else top_pitch = juce::jlimit(12, 127, top_pitch + (d.deltaY > 0 ? 2 : -2));
        if (on_view) on_view();
        repaint();
    }

private:
    static constexpr int kRuler = 24;
    void fit_rows() {
        if (chosen >= lanes.size()) return;
        const auto& l = lanes[chosen];
        row = juce::jlimit(9.0f, 24.0f, float(getHeight() - roll_top()) / float(l.hi - l.lo + 5));
        top_pitch = l.hi + 2;
    }
    void paint_roll(juce::Graphics& g) const {
        const int top = roll_top();
        for (int p = top_pitch; p >= 0; --p) {
            const float y = float(top) + float(top_pitch - p) * row;
            if (y > float(getHeight())) break;
            g.setColour(juce::MidiMessage::isMidiNoteBlack(p) ? kBlackRow : kPanel), g.fillRect(float(kHead), y, float(getWidth() - kHead), row - 1);
        }
    }
    void paint_bars(juce::Graphics& g) const {
        if (!studio.edit) return;
        const double beat = 60 / studio.bpm;
        const int per_bar = std::max(1, studio.edit->tempoSequence.getTimeSig(0)->numerator.get());
        int step = beat * view.pps >= 12 ? 1 : per_bar;
        while (step * beat * view.pps < 12) step *= 2;
        g.setFont(font(13));
        for (long k = long(std::ceil(view.left / beat / step)) * step; ; k += step) {
            const float x = float(kHead) + view.x(double(k) * beat);
            if (x > float(getWidth())) break;
            const bool bar = k % per_bar == 0;
            g.setColour(bar ? kBar : kBeat), g.fillRect(x, bar ? 4.0f : 16.0f, 1.0f, float(getHeight()));
            if (bar && step * beat * view.pps * (step < per_bar ? per_bar : 1) > 30) g.setColour(kMuted), g.drawText(juce::String(k / per_bar + 1), int(x) + 4, 2, 50, 16, juce::Justification::left);
        }
    }
    void paint_heads(juce::Graphics& g) const {
        const int lh = lane_height();
        for (std::size_t i = 0; i < lanes.size(); ++i) {
            juce::Rectangle<int> r(0, kRuler + int(i) * lh, kHead, lh - 1);
            g.setColour(i == chosen ? kRaised : kPanel), g.fillRect(r);
            g.setColour(part_colour(i)), g.fillRect(r.withWidth(4));
            const bool muted = studio.parts[i].track->isMuted(false);
            g.setColour(muted ? kMuted : kText), g.setFont(font(std::min(14.0f, float(lh) - 2), i == chosen));
            g.drawText(lanes[i].name, r.withTrimmedLeft(10).withTrimmedRight(36), juce::Justification::centredLeft);
            g.setColour(muted ? kHeard : kMuted), g.drawText(muted ? "off" : "on", r.removeFromRight(32), juce::Justification::centredLeft);
        }
        if (chosen >= lanes.size()) return;
        const juce::Graphics::ScopedSaveState keep(g);
        g.setFont(font(std::min(13.0f, row)));
        g.reduceClipRegion(0, roll_top(), kHead, getHeight() - roll_top());
        for (int p = top_pitch; p >= 0; --p) {
            const float y = float(roll_top()) + float(top_pitch - p) * row;
            if (y > float(getHeight())) break;
            const bool black = juce::MidiMessage::isMidiNoteBlack(p);
            g.setColour(black ? kBlackRow : Colour(0xffd5d7dc)), g.fillRect(float(kHead - 40), y, 40.0f, row - 1);
            if (p % 12 == 0) g.setColour(kApp), g.drawText(juce::MidiMessage::getMidiNoteName(p, true, true, 4), juce::Rectangle<float>(float(kHead - 36), y, 34, row), juce::Justification::centredLeft);
        }
    }

    Studio& studio;
    View& view;
    float row = 14;
    int top_pitch = 84;
};

// The computer's own sound card by JACK, which is also how PipeWire is reached without ALSA's 70 ms.
// JUCE lists every JACK program as a device and takes the first; JACK itself says which are real.
void use_jack(juce::AudioDeviceManager& devices) {
    juce::DynamicLibrary lib("libjack.so.0");
    const auto open = reinterpret_cast<void* (*)(const char*, int, int*, ...)>(lib.getFunction("jack_client_open"));
    const auto ports_of = reinterpret_cast<const char** (*)(void*, const char*, const char*, unsigned long)>(lib.getFunction("jack_get_ports"));
    const auto done = reinterpret_cast<void (*)(void*)>(lib.getFunction("jack_free"));
    const auto close = reinterpret_cast<int (*)(void*)>(lib.getFunction("jack_client_close"));
    if (!open || !ports_of || !done || !close) return;
    constexpr int kDontStart = 1;
    constexpr unsigned long kIn = 1, kOut = 2, kPhysical = 4;
    int status = 0;
    void* client = open("f0craft-look", kDontStart, &status);
    if (!client) return;
    const auto first = [&](unsigned long side) {
        juce::String name;
        if (const char** p = ports_of(client, nullptr, "32 bit float mono audio", side | kPhysical)) name = juce::String::fromUTF8(p[0]).upToFirstOccurrenceOf(":", false, false), done(p);
        return name;
    };
    auto setup = devices.getAudioDeviceSetup();
    setup.outputDeviceName = first(kIn), setup.inputDeviceName = first(kOut);
    setup.useDefaultInputChannels = setup.useDefaultOutputChannels = true;
    close(client);
    if (setup.outputDeviceName.isEmpty()) return;
    devices.setCurrentAudioDeviceType("JACK", true);
    devices.setAudioDeviceSetup(setup, true);
}

// --silent: a sound card that plays to nobody, for tests.
struct Nobody {
    explicit Nobody(te::Engine& e) : io(e.getDeviceManager().getHostedAudioDeviceInterface()) {
        io.initialise({}), io.prepareToPlay(48000, 128), e.getDeviceManager().dispatchPendingUpdates();
        thread = std::thread([this] {
            juce::AudioBuffer<float> b(2, 128);
            juce::MidiBuffer m;
            for (auto next = std::chrono::steady_clock::now(); !stop; std::this_thread::sleep_until(next += std::chrono::microseconds(2667))) b.clear(), m.clear(), io.processBlock(b, m);
        });
    }
    ~Nobody() { stop = true, thread.join(); }
    te::HostedAudioDeviceInterface& io;
    std::atomic<bool> stop{false};
    std::thread thread;
};

struct Look : juce::LookAndFeel_V4 {
    Look() : LookAndFeel_V4({kApp, kPanel, kPanel, kBar, kText, kLane, kText, kSelect, kText}) {}
};

class Main : public juce::Component, juce::ListBoxModel {
public:
    explicit Main(const juce::StringArray& args) : engine(std::make_unique<te::PropertyStorage>(args.contains("--silent") ? "f0craft-test" : "f0craft"), nullptr, std::make_unique<Behaviour>()), studio(engine), timeline(studio, view) {
        if (const int i = args.indexOf("--library"); i >= 0) library = args[i + 1].toStdString();
        if (const int i = args.indexOf("--check"); i >= 0) check = juce::File::getCurrentWorkingDirectory().getChildFile(args[i + 1]);
        juce::LookAndFeel::setDefaultLookAndFeel(&look);
        setWantsKeyboardFocus(true);
        for (auto* c : std::initializer_list<juce::Component*>{&list, &play, &clock, &speed, &speed_label, &heard_label, &device_label, &setup, &timeline, &message}) addAndMakeVisible(c);
        list.setModel(this), list.setRowHeight(34), list.setColour(juce::ListBox::backgroundColourId, kPanel);
        play.onClick = [this] { toggle(); };
        play.setWantsKeyboardFocus(false), setup.setWantsKeyboardFocus(false);
        speed.setRange(0.5, 1.25, 0.05), speed.setValue(1, juce::dontSendNotification), speed.setDoubleClickReturnValue(true, 1);
        speed.setTextValueSuffix(""), speed.setWantsKeyboardFocus(false);
        speed.textFromValueFunction = [](double v) { return juce::String(juce::roundToInt(v * 100)) + " %"; };
        speed.valueFromTextFunction = [](const juce::String& t) { return t.getDoubleValue() / 100; };
        speed.updateText();
        speed.onValueChange = [this] { studio.set_speed(speed.getValue()); };
        clock.setFont(font(26, true)), heard_label.setFont(font(26, true)), heard_label.setColour(juce::Label::textColourId, kHeard);
        device_label.setColour(juce::Label::textColourId, kMuted), message.setColour(juce::Label::textColourId, kHeard), message.setJustificationType(juce::Justification::centred);
        setup.onClick = [this] { open_setup(); };
        if (args.contains("--silent")) nobody = std::make_unique<Nobody>(engine);
        else {
            auto& devices = engine.getDeviceManager();
            const bool chosen = engine.getPropertyStorage().getXmlProperty(te::SettingID::audio_device_setup) != nullptr;
            setenv("PIPEWIRE_LATENCY", "128/48000", 0);
            devices.initialise(2, 2);
            if (!chosen) use_jack(devices.deviceManager);  // what Setup was told before stays
            engine.getDeviceManager().deviceManager.addAudioCallback(&heard);
        }
        read_library();
        setSize(1280, 760);
        if (const int i = args.indexOf("--song"); i >= 0)  // once the sound card runs
            juce::Timer::callAfterDelay(500, [this, id = args[i + 1].toStdString()] {
                for (std::size_t k = 0; k < entries.size(); ++k)
                    if (entries[k].id == id) list.selectRow(int(k));
            });
    }
    ~Main() override {
        if (loading.joinable()) loading.join();
        engine.getDeviceManager().deviceManager.removeAudioCallback(&heard);
        juce::LookAndFeel::setDefaultLookAndFeel(nullptr);
    }

    void resized() override {
        auto r = getLocalBounds();
        auto top = r.removeFromTop(64).reduced(12, 12);
        play.setBounds(top.removeFromLeft(90)), top.removeFromLeft(16);
        clock.setBounds(top.removeFromLeft(130));
        speed_label.setBounds(top.removeFromLeft(54)), speed.setBounds(top.removeFromLeft(240)), top.removeFromLeft(16);
        setup.setBounds(top.removeFromRight(80)), top.removeFromRight(8);
        heard_label.setBounds(top.removeFromLeft(90)), device_label.setBounds(top);
        list.setBounds(r.removeFromLeft(240)), timeline.setBounds(r);
        message.setBounds(r.withSizeKeepingCentre(std::min(r.getWidth(), 600), 80));
    }
    void paint(juce::Graphics& g) override { g.fillAll(kPanel); }
    bool keyPressed(const juce::KeyPress& k) override {
        if (k == juce::KeyPress::spaceKey) return toggle(), true;
        if (k == juce::KeyPress::homeKey) return studio.go_to(0), true;
        if (k.getTextCharacter() == 'z') return fit(), true;
        if (k.getTextCharacter() == '-' || k.getTextCharacter() == '+') return speed.setValue(speed.getValue() + (k.getTextCharacter() == '+' ? 0.05 : -0.05)), true;
        return false;
    }

private:
    int getNumRows() override { return int(entries.size()); }
    void paintListBoxItem(int i, juce::Graphics& g, int w, int h, bool on) override {
        if (on) g.fillAll(kRaised), g.setColour(kSelect), g.fillRect(0, 0, 3, h);
        g.setColour(kText), g.setFont(font(15, on)), g.drawText(juce::String::fromUTF8(entries[std::size_t(i)].title.c_str()), 12, 0, w - 16, h, juce::Justification::centredLeft);
    }
    void selectedRowsChanged(int i) override { if (i >= 0) open(entries[std::size_t(i)]); }

    void read_library() {
        try {
            entries = songs(library);
            message.setText(entries.empty() ? "Your library is empty. Import a song in the web Studio first." : "Choose a song", juce::dontSendNotification);
        } catch (const std::exception& e) {
            message.setText(juce::String("No library yet: ") + e.what(), juce::dontSendNotification);
        }
        list.updateContent();
    }

    void open(const Entry& e) {
        if (loading.joinable()) loading.join();
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        try {
            studio.open(song(library, e));
        } catch (const std::exception& x) {
            return message.setText(juce::String("This song can't be opened: ") + x.what(), juce::dontSendNotification);
        }
        speed.setValue(1, juce::dontSendNotification), speed.updateText();
        message.setText("", juce::dontSendNotification);
        timeline.read_notes(), fit();
        opened_ms = juce::Time::getMillisecondCounterHiRes() - t0;
        if (e.audio_path.empty()) return;
        // The first time a recording is decoded, which takes a moment: the notes are there meanwhile.
        const auto folder = juce::File::getSpecialLocation(juce::File::userHomeDirectory).getChildFile(".cache/f0craft/decoded");
        loading = std::thread([this, e, folder, n = ++opening, self = juce::Component::SafePointer<Main>(this)] {
            juce::File wav;
            juce::String wrong;
            try { wav = Studio::decoded(e.audio_path, folder); } catch (const std::exception& x) { wrong = x.what(); }
            juce::MessageManager::callAsync([self, wav, wrong, n] {
                if (!self || self->opening != n) return;
                if (wrong.isNotEmpty()) return self->message.setText("The recording can't be played: " + wrong, juce::dontSendNotification);
                self->studio.add_recording(wav);
                self->timeline.repaint();
            });
        });
    }

    void toggle() {
        studio.playing() ? studio.stop() : studio.play();
        if (studio.playing()) timeline.sung.clear();
    }
    void fit() { view.left = 0, view.pps = std::max(1.0, (timeline.getWidth() - kHead) / std::max(1.0, studio.length())), timeline.repaint(); }

    void frame() {  // with every picture of the screen
        ++frames;
        const bool on = studio.playing();
        play.setButtonText(on ? "Stop" : "Play");
        play.setColour(juce::TextButton::buttonColourId, on ? kRaised : kPlay.darker(0.5f));
        const double t = studio.song_time();
        clock.setText(juce::String(int(t) / 60) + ":" + juce::String(t - 60 * (int(t) / 60), 1).paddedLeft('0', 4), juce::dontSendNotification);
        bool any = false;
        heard.read([&](const Heard::Pitch& p) {
            any = true, last_heard = juce::Time::getMillisecondCounter();
            heard_label.setText(juce::MidiMessage::getMidiNoteName(juce::roundToInt(p.midi), true, true, 4), juce::dontSendNotification);
            if (on) timeline.sung.push_back({t - p.age_sec * studio.speed(), p.midi});
        });
        while (timeline.sung.size() > 20'000) timeline.sung.pop_front();
        if (last_heard && juce::Time::getMillisecondCounter() - last_heard > 700) last_heard = 0, heard_label.setText("", juce::dontSendNotification);
        if (on) {  // the view turns a page as the line reaches its end
            const double seen = (timeline.getWidth() - kHead) / view.pps;
            if (t > view.left + seen * 0.95 || t < view.left) view.left = std::max(0.0, t - seen * 0.05);
        }
        if (on || any || t != shown) shown = t, timeline.repaint();
        if (frames % 60 == 0) {
            auto* d = engine.getDeviceManager().deviceManager.getCurrentAudioDevice();
            device_label.setText(d ? d->getName() + ", " + juce::String(1000.0 * d->getCurrentBufferSizeSamples() / d->getCurrentSampleRate(), 1) + " ms buffer, " + juce::String(juce::roundToInt(heard.latency_ms())) + " ms in and out" : "No sound card: see Setup",
                                 juce::dontSendNotification);
        }
        if (check != juce::File() && (studio.edit || entries.empty())) run_check();
    }

    void open_setup() {
        auto* c = new juce::AudioDeviceSelectorComponent(engine.getDeviceManager().deviceManager, 1, 2, 2, 2, true, false, true, false);
        c->setSize(500, 450);
        juce::DialogWindow::LaunchOptions o;
        o.content.setOwned(c), o.dialogTitle = "Sound and MIDI", o.dialogBackgroundColour = kPanel, o.launchAsync();
    }

    // --check FILE: opens the song, plays it for five seconds scrolling and zoomed out, says how the drawing
    // did, leaves a picture and quits.
    void run_check() {
        const auto now = juce::Time::getMillisecondCounterHiRes();
        if (!check_from) return studio.play(), check_from = now, check_frames = frames, timeline.paint_ms = timeline.worst_ms = 0, timeline.paints = 0, void();
        if (timeline.paints > 150) view.pps = 120;
        if (now - check_from < 5000) return;
        std::size_t notes = 0;
        for (const auto& l : timeline.lanes) notes += l.notes.size();
        std::printf("%zu parts, %zu notes, opened in %.0f ms; %.1f frames a second, %.1f ms to draw one, %.1f ms at worst; at %.2f s of the song; %s\n", timeline.lanes.size(), notes, opened_ms,
                    double(frames - check_frames) * 1000 / (now - check_from), timeline.paint_ms / std::max(1, timeline.paints), timeline.worst_ms, studio.song_time(),
                    device_label.getText().toRawUTF8());
        std::fflush(stdout);
        juce::FileOutputStream out(check);
        out.setPosition(0), out.truncate();
        juce::PNGImageFormat().writeImageToStream(createComponentSnapshot(getLocalBounds()), out);
        check = juce::File();
        juce::JUCEApplication::quit();
    }

    Look look;
    std::filesystem::path library = library_file();
    te::Engine engine;
    std::unique_ptr<Nobody> nobody;
    Studio studio;
    Heard heard;
    View view;
    Timeline timeline;
    std::vector<Entry> entries;
    juce::ListBox list;
    juce::TextButton play{"Play"}, setup{"Setup"};
    juce::Slider speed{juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight};
    juce::Label clock, speed_label{{}, "Speed"}, heard_label, device_label, message;
    std::thread loading;
    int opening = 0;
    juce::uint32 last_heard = 0;
    double shown = -1, opened_ms = 0, check_from = 0;
    long frames = 0, check_frames = 0;
    juce::File check;
    juce::VBlankAttachment vblank{this, [this] { frame(); }};
};

struct Window : juce::DocumentWindow {
    explicit Window(const juce::StringArray& args) : DocumentWindow("F0Craft", kPanel, allButtons) {
        setUsingNativeTitleBar(true), setContentOwned(new Main(args), true), setResizable(true, false), setResizeLimits(900, 500, 10000, 10000);
        centreWithSize(getWidth(), getHeight()), setVisible(true);
        getContentComponent()->grabKeyboardFocus();
    }
    void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }
};

struct App : juce::JUCEApplication {
    const juce::String getApplicationName() override { return "F0Craft"; }
    const juce::String getApplicationVersion() override { return F0CRAFT_VERSION; }
    void initialise(const juce::String&) override { window = std::make_unique<Window>(getCommandLineParameterArray()); }
    void shutdown() override { window = nullptr; }
    std::unique_ptr<Window> window;
};

}  // namespace

START_JUCE_APPLICATION(App)
