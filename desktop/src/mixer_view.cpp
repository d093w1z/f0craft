#include "mixer_view.hpp"

#include "model.hpp"
#include "tracks_view.hpp"

#include <cmath>

namespace f0craft::desk {

namespace {
constexpr int kStrip = 100, kSlots = 3;
constexpr float kFloor = -60;

std::string db_text(double d) { return juce::String(d, 1).toStdString() + " dB"; }
std::string pct_text(double d) { return std::to_string(int(std::lround(d))) + "%"; }
double pct_parse(const std::string& s) { return juce::String(s).getDoubleValue(); }
std::string sec_text(double d) { return juce::String(d, 2).toStdString() + " s"; }
double db_parse(const std::string& s) { return juce::String(s).getDoubleValue(); }
std::string pan_text(double p) {
    const int n = int(std::lround(p * 100));
    return n == 0 ? "C" : (n < 0 ? "L " : "R ") + std::to_string(std::abs(n));
}
double pan_parse(const std::string& s) {
    const auto t = juce::String(s).trim().toUpperCase();
    if (t.startsWith("C")) return 0;
    const double v = t.retainCharacters("0123456789.-").getDoubleValue() / 100;
    return t.startsWith("L") ? -std::abs(v) : std::abs(v);
}
juce::Colour colour_of(const te::Track& t) {
    const auto c = t.getColour();
    return c.getAlpha() > 0 ? c : part_colour(part_swatch(t.getName().toLowerCase().toStdString(), t.itemID.toString().toStdString()));
}
te::PluginList& plugins_of(Project& p, te::AudioTrack* t) { return t ? t->pluginList : p.edit->getMasterPluginList(); }
// The effects: what is in the list but the volume and the meter.
std::vector<te::Plugin*> effects(te::PluginList& l) {
    std::vector<te::Plugin*> v;
    for (auto* x : l)
        if (!dynamic_cast<te::VolumeAndPanPlugin*>(x) && !dynamic_cast<te::LevelMeterPlugin*>(x)) v.push_back(x);
    return v;
}
}  // namespace

struct MixerView::Strip : juce::Component {
    Strip(MixerView& x, Project& pr, te::AudioTrack* tr) : v(x), p(pr), t(tr),
        mute("M", [this] { p.set_mute(*t, !t->isMuted(false)); }, Button::chip), solo("S", [this] { p.set_solo(*t, !t->isSolo(false)); }, Button::chip),
        pan("Pan", {-1, 1, .01, 0}, 0, pan_text, pan_parse, [this](double d) { t ? p.set_pan(*t, float(d)) : p.set_master_pan(float(d)); }),
        volume("Volume", {-60, 6, .5, 0}, 0, db_text, db_parse, [this](double d) { t ? p.set_volume(*t, float(d)) : p.set_master_volume(float(d)); }),
        sound("", [this] { choose(); }, Button::plain),
        tone("Tone", {0, 100, 1, 70}, 70, pct_text, pct_parse, [this](double d) { p.set_tone(*t, float(d / 100)); }),
        release("Release", {.01, 5, .01, .3}, .3, sec_text, db_parse, [this](double d) { p.set_release(*t, float(d)); }) {
        vol = t ? te::VolumeAndPanPlugin::Ptr(t->getVolumePlugin()) : p.edit->getMasterVolumePlugin();
        auto& list = plugins_of(p, t);
        meter = list.findFirstPluginOfType<te::LevelMeterPlugin>();
        if (meter) meter->measurer.addClient(client);
        mute.tip("Mute"), solo.tip("Solo"), pan.min_width = volume.min_width = 40;
        pan.setTitle("Pan"), volume.setTitle("Volume");
        if (t) addAndMakeVisible(mute), addAndMakeVisible(solo);
        addAndMakeVisible(pan), addAndMakeVisible(volume);
        if (t && p.sound_of(*t).isNotEmpty()) {
            sound.left = true, sound.tip("Instrument");
            tone.min_width = release.min_width = 40, tone.setTitle("Tone"), release.setTitle("Release");
            addAndMakeVisible(sound), addAndMakeVisible(tone), addAndMakeVisible(release);
            has_sound = true;
        }
        for (auto* e : effects(list)) {
            te::Plugin::Ptr keep(e);
            auto& b = *slots.emplace_back(std::make_unique<Button>(e->getName().toStdString(), [keep] { keep->showWindowExplicitly(); }, Button::plain));
            b.left = true, b.tip(e->getName().toStdString() + ": its window");
            if (!e->isEnabled()) b.ink = Token::muted;
        }
        while (slots.size() < kSlots) slots.emplace_back(std::make_unique<Button>("Empty", [] {}, Button::plain))->enabled(false).left = true;
        for (auto& b : slots) addAndMakeVisible(*b);
        signature = names(p, t);
        update();
    }
    ~Strip() override { if (meter) meter->measurer.removeClient(client); }
    static juce::String names(Project& p, te::AudioTrack* t) {
        juce::String s;
        for (auto* e : effects(plugins_of(p, t))) s << e->itemID.toString() << e->getName() << int(e->isEnabled()) << ";";
        if (t) s << p.sound_of(*t);
        return s;
    }

    MixerView& v;
    Project& p;
    te::AudioTrack* t;  // null: the master
    te::VolumeAndPanPlugin::Ptr vol;
    juce::ReferenceCountedObjectPtr<te::LevelMeterPlugin> meter;
    te::LevelMeasurer::Client client;
    Button mute, solo;
    Value pan, volume;
    Button sound;
    Value tone, release;
    bool has_sound = false;
    std::unique_ptr<juce::FileChooser> chooser;
    void choose() {
        std::vector<Command> menu;
        for (int i = 0; i < Project::kSounds; ++i) {
            const auto s = Project::Sound(i);
            menu.push_back({Project::sound_name(s), "", [this, s] { p.set_sound(*t, s); }});
        }
        menu.push_back({});
        menu.push_back({"Samples from a folder…", "", [this] {
            chooser = std::make_unique<juce::FileChooser>("A folder of samples named by note (C4.wav)", juce::File::getSpecialLocation(juce::File::userMusicDirectory));
            chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories, [this](const juce::FileChooser& c) {
                if (c.getResult().isDirectory()) p.set_samples(*t, c.getResult());
            });
        }});
        open_menu(menu);
    }
    std::vector<std::unique_ptr<Button>> slots;
    juce::String signature;
    float level[2] = {kFloor, kFloor};
    juce::Rectangle<int> bars;

    void update() {
        if (t) mute.lit(t->isMuted(false)), solo.lit(t->isSolo(false));
        if (vol) pan.set(vol->getPan()), volume.set(vol->getVolumeDb());
        if (has_sound) {
            sound.label(p.sound_of(*t).toStdString());
            const bool synth = p.tone_of(*t) >= 0;
            tone.setEnabled(synth), release.setEnabled(synth);
            if (synth) tone.set(p.tone_of(*t) * 100), release.set(p.release_of(*t));
        }
        repaint();
    }
    // The meter: drawn again only while something sounds, or while it falls back to rest.
    void meter_frame() {
        if (!meter) return;
        bool moved = false;
        for (int c = 0; c < 2; ++c) {
            const float now = std::max(kFloor, client.getAndClearAudioLevel(c).dB), was = level[c];
            level[c] = std::max(now, was - 1.5f);
            moved |= level[c] != was;
        }
        if (moved) repaint(bars), ++v.meter_paints;
    }
    void resized() override {
        auto r = getLocalBounds().reduced(6, 0).withTrimmedTop(30);
        for (auto& b : slots) b->setBounds(r.removeFromTop(22)), r.removeFromTop(2);
        if (has_sound) sound.setBounds(r.removeFromTop(22)), r.removeFromTop(2), tone.setBounds(r.removeFromTop(24)), r.removeFromTop(2), release.setBounds(r.removeFromTop(24)), r.removeFromTop(2);
        r.removeFromTop(4), pan.setBounds(r.removeFromTop(24)), r.removeFromTop(4);
        if (t) {
            auto ms = r.removeFromTop(24);
            mute.setBounds(ms.removeFromLeft(ms.getWidth() / 2 - 2)), ms.removeFromLeft(4), solo.setBounds(ms);
            r.removeFromTop(4);
        }
        volume.setBounds(r.removeFromBottom(24)), r.removeFromBottom(6);
        bars = r.withSizeKeepingCentre(18, r.getHeight());
    }
    void paint(juce::Graphics& g) override {
        g.setColour(colour(Token::raised)), g.fillRect(getLocalBounds().withTrimmedRight(1));
        g.setColour(colour(Token::border)), g.fillRect(getWidth() - 1, 0, 1, getHeight());
        if (t) g.setColour(colour_of(*t)), g.fillRect(0, 0, getWidth() - 1, 4);
        g.setColour(colour(Token::text)), g.setFont(font(1, true));
        g.drawText(t ? t->getName() : juce::String("Master"), juce::Rectangle<int>(8, 6, getWidth() - 16, 20), juce::Justification::centredLeft, true);
        if (!meter) return;
        for (int c = 0; c < 2; ++c) {
            const auto b = bars.withWidth(8).withX(bars.getX() + c * 10).toFloat();
            g.setColour(colour(Token::lane)), g.fillRect(b);
            const float f = (level[c] - kFloor) / -kFloor, top = b.getBottom() - b.getHeight() * std::clamp(f, 0.f, 1.f);
            g.setColour(colour(level[c] > -0.1f ? Token::meter_clip : level[c] > -6 ? Token::meter_warn : Token::meter_ok));
            g.fillRect(b.withTop(top));
        }
    }
};

MixerView::MixerView() {
    scroll_.setViewedComponent(&row_, false), scroll_.setScrollBarsShown(false, true);
    addAndMakeVisible(scroll_);
    setTitle("Mixer");
}
MixerView::~MixerView() { use(nullptr); }

void MixerView::use(Project* p) {
    state_.removeListener(this);  // its project may be gone already
    strips.clear(), tracks_.clear(), p_ = p, state_ = p ? p->edit->state : juce::ValueTree();
    state_.addListener(this);
    refresh();
}
void MixerView::valueTreePropertyChanged(juce::ValueTree& t, const juce::Identifier&) {
    if (!t.hasType(te::IDs::TRANSPORT)) dirty_ = true;
}
void MixerView::refresh() {
    dirty_ = false;
    const auto now = p_ ? Lanes::of(*p_) : std::vector<te::AudioTrack*>{};
    bool same = now == tracks_ && strips.size() == now.size() + (p_ ? 1 : 0);
    for (std::size_t i = 0; same && i < strips.size(); ++i) same = strips[i]->signature == Strip::names(*p_, strips[i]->t);
    if (same) {
        for (auto& s : strips) s->update();
        return;
    }
    strips.clear(), tracks_ = now;
    if (!p_) return repaint();
    for (auto* t : now) row_.addAndMakeVisible(*strips.emplace_back(std::make_unique<Strip>(*this, *p_, t)));
    addAndMakeVisible(*strips.emplace_back(std::make_unique<Strip>(*this, *p_, nullptr)));
    resized(), repaint();
}
void MixerView::frame() {
    if (dirty_) refresh();
    for (auto& s : strips) s->meter_frame();
}
void MixerView::resized() {
    auto r = getLocalBounds();
    if (!strips.empty()) strips.back()->setBounds(r.removeFromRight(kStrip + 8).withTrimmedLeft(8));
    scroll_.setBounds(r);
    const int n = int(strips.size()) - 1, bar = n * kStrip > r.getWidth() ? scroll_.getScrollBarThickness() : 0;
    row_.setSize(std::max(0, n) * kStrip, r.getHeight() - bar);
    for (int i = 0; i < n; ++i) strips[std::size_t(i)]->setBounds(i * kStrip, 0, kStrip, row_.getHeight());
}
void MixerView::paint(juce::Graphics& g) {
    if (p_) return;
    g.setColour(colour(Token::muted)), g.setFont(font());
    g.drawText("Open a project to mix its tracks.", getLocalBounds(), juce::Justification::centred);
}

}  // namespace f0craft::desk
