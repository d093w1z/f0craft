// A project's tracks on one timeline: a ruler with the bars and the loop, a lane for each track with its
// header at the left, its clips as their sound's outline or their notes. A double-click on a part opens its
// notes below, read only for now.
#pragma once

#include "export.hpp"
#include "kit.hpp"
#include "project.hpp"
#include "separate.hpp"
#include "timeline.hpp"

#include <map>

namespace f0craft::desk {

class Model;

// Where every lane is, and what is at a point. No window: the tests use it.
struct Lanes {
    // The ruler is the bars above the tempo and metre lane; under each track its automation lanes.
    static constexpr int kHead = 220, kBar = 26, kTempo = 22, kRuler = kBar + kTempo, kLane = 66, kAuto = 46;
    Timeline line{40, 0, kHead};
    int scroll_y = 0;
    std::vector<te::AudioTrack*> tracks;  // top to bottom
    std::vector<std::vector<te::AutomatableParameter*>> autos;  // shown under each track

    int row(std::size_t i) const { return kLane + (i < autos.size() ? int(autos[i].size()) * kAuto : 0); }
    int offset(std::size_t i) const { int y = 0; for (std::size_t k = 0; k < i && k < tracks.size(); ++k) y += row(k); return y; }
    int top(std::size_t i) const { return kRuler + offset(i) - scroll_y; }
    int height() const { return offset(tracks.size()); }
    int index_at(float y) const {
        if (y < float(kRuler)) return -1;
        for (std::size_t i = 0; i < tracks.size(); ++i) if (y < float(top(i) + row(i))) return int(i);
        return -1;
    }
    // The automation lane at y, and its top; null in a track's own lane.
    te::AutomatableParameter* auto_at(float y, int* lane_top = nullptr) const {
        const int i = index_at(y);
        if (i < 0 || std::size_t(i) >= autos.size()) return nullptr;
        const int k = int(std::floor((y - float(top(std::size_t(i)) + kLane)) / float(kAuto)));
        if (k < 0 || k >= int(autos[std::size_t(i)].size())) return nullptr;
        if (lane_top) *lane_top = top(std::size_t(i)) + kLane + k * kAuto;
        return autos[std::size_t(i)][std::size_t(k)];
    }
    te::Clip* clip_at(juce::Point<float> p) const {
        const int i = p.x < float(kHead) ? -1 : index_at(p.y);
        if (i < 0 || p.y >= float(top(std::size_t(i)) + kLane)) return nullptr;
        const double s = line.T(p.x);
        const auto& clips = tracks[std::size_t(i)]->getClips();
        for (int k = clips.size(); --k >= 0;)  // the one drawn last is on top
            if (const auto r = clips[k]->getPosition().time; s >= r.getStart().inSeconds() && s < r.getEnd().inSeconds()) return clips[k];
        return nullptr;
    }
    // The clips selected.
    std::vector<te::Clip::Ptr> picked;
    bool has(const te::Clip* c) const { return std::any_of(picked.begin(), picked.end(), [c](const auto& p) { return p.get() == c; }); }
    std::vector<te::Clip*> selected() const {
        std::vector<te::Clip*> v;
        for (const auto& p : picked) if (p->state.getParent().isValid()) v.push_back(p.get());
        return v;
    }
    // A click: that clip alone, or with Shift added or taken out. One already selected keeps the rest, to drag them.
    void click(te::Clip* c, bool shift) {
        if (shift) { if (!c) return; if (has(c)) std::erase_if(picked, [c](const auto& p) { return p.get() == c; }); else picked.push_back(c); return; }
        if (!c || !has(c)) picked.clear();
        if (c && !has(c)) picked.push_back(c);
    }
    // `base` and the clips the box crosses.
    void box(juce::Rectangle<float> r, std::vector<te::Clip::Ptr> base) {
        picked = std::move(base);
        for (std::size_t i = 0; i < tracks.size(); ++i) {
            if (float(top(i) + kLane) < r.getY() || float(top(i)) > r.getBottom()) continue;
            for (auto* c : tracks[i]->getClips())
                if (const auto t = c->getPosition().time; line.X(t.getEnd().inSeconds()) >= r.getX() && line.X(t.getStart().inSeconds()) <= r.getRight() && !has(c)) picked.push_back(c);
        }
    }
    void all() {
        picked.clear();
        for (auto* t : tracks) for (auto* c : t->getClips()) picked.push_back(c);
    }
    // As the roll snaps: to a beat, an 1/8 or a 1/16 as the zoom allows; `free` (Alt) to the millisecond.
    double snap(double t, bool free) const {
        const double wide = line.beat_len * line.pps;
        return line.snap(t, wide >= 96 ? 4 : wide >= 48 ? 2 : 1, free);
    }
    // A project's tracks; the keyboard's own is not one to show.
    static std::vector<te::AudioTrack*> of(const Project& p) {
        std::vector<te::AudioTrack*> v;
        for (auto* t : p.tracks()) if (t != p.keys.get()) v.push_back(t);
        return v;
    }
    // The project's tempo and metre, for the ruler and the grid; with changes, every beat where it falls.
    std::vector<umds::Beat> grid;
    void tempo_of(const te::Edit& e) {
        const auto& ts = e.tempoSequence;
        const double bpm = ts.getTempo(0)->getBpm();
        line.beat_len = bpm > 0 ? 60 / bpm : 0, line.per_bar = std::max(1, ts.getTimeSig(0)->numerator.get());
        grid.clear(), line.beats = nullptr;
        if (ts.getNumTempos() < 2 && ts.getNumTimeSigs() < 2) return;
        const double until = std::max(600.0, e.getLength().inSeconds() + 120);
        for (int bar = 0; bar < 4000; ++bar) {
            const auto b0 = ts.toBeats(te::tempo::BarsAndBeats{.bars = bar});
            if (ts.toTime(b0).inSeconds() > until) break;
            const int n = std::max(1, ts.getTimeSigAt(b0).numerator.get());
            for (int k = 0; k < n; ++k) grid.push_back({ts.toTime(b0 + te::BeatDuration::fromBeats(k)).inSeconds(), int(grid.size()), k == 0, 1, "tempo"});
        }
        line.beats = &grid;
    }
};

class TracksView : public juce::Component, public juce::FileDragAndDropTarget, juce::ValueTree::Listener, juce::ScrollBar::Listener {
public:
    explicit TracksView(Model& m);
    ~TracksView() override;
    void changed(int what);  // Model::What
    void frame();            // with every picture of the screen
    void resized() override;
    // Audio and MIDI files into the project: at a point of this view (dropped), or at the playhead (none).
    void bring(const juce::StringArray& files, std::optional<juce::Point<int>> at);
    void import_dialog();  // Ctrl I
    // Which tracks, which stretch, which format, how many files; then where, then a progress bar. Ctrl Shift E
    void export_dialog();
    // Of the actions with keys, those on clips: select all, remove, clear, split, duplicate.
    bool can(juce::CommandID id) const;
    void act(juce::CommandID id);
    bool isInterestedInFileDrag(const juce::StringArray&) override { return shown != nullptr; }
    void filesDropped(const juce::StringArray& files, int x, int y) override { bring(files, juce::Point<int>(x, y)); }

    // A MIDI clip to edit in the piano roll; null closes it.
    void open(te::MidiClip* c);
    void practise(te::AudioTrack& t, te::MidiClip* c);  // its roll, played along with and scored
    te::MidiClip* open_clip() const { return opened.get(); }
    std::function<void()> on_open;
    double paint_ms = 0, worst_ms = 0;  // of the still picture
    int paints = 0;

private:
    struct Still;
    struct Live;
    struct Header;
    friend struct Still;
    friend struct Live;
    friend struct Header;

    void use(const Project* p);
    Project* proj() const { return const_cast<Project*>(shown); }
    void menu(te::AudioTrack* on);  // right-click on a header, or on the lanes with none
    void clip_menu(double at);      // right-click on a clip, at that time
    void tempo_menu(double at);     // a click on the tempo lane, at that time
    void tempo_dialog(int bar);
    void shift_dialog();  // the selected clips of sound
    std::unique_ptr<juce::AlertWindow> tempo_window, shift_window;
    // The automation lanes shown, by track.
    std::map<juce::String, std::vector<te::AutomatableParameter::Ptr>> shown_autos;
    void show_auto(te::AudioTrack& t, te::AutomatableParameter& a);  // or hide it
    double playhead() const { return shown ? shown->edit->getTransport().getPosition().inSeconds() : 0; }
    void refresh();  // the edit changed
    void again();    // draw the still pictures again
    void zoom(double f, double px);
    void wheel(const juce::MouseEvent& e, const juce::MouseWheelDetails& w);
    void scroll_to(double x, double y, bool by_hand);
    void follow_on(bool on);
    int view_w() const;
    int lanes_h() const;  // of what shows the lanes, the ruler too
    double end() const;
    te::Edit* edit() const { return shown ? shown->edit.get() : nullptr; }

    void valueTreePropertyChanged(juce::ValueTree& t, const juce::Identifier&) override;
    void valueTreeChildAdded(juce::ValueTree&, juce::ValueTree&) override { dirty = true; }
    void valueTreeChildRemoved(juce::ValueTree&, juce::ValueTree&, int) override { dirty = true; }
    void scrollBarMoved(juce::ScrollBar* b, double to) override { b == &bar_x ? scroll_to(to, lanes.scroll_y, true) : scroll_to(lanes.line.scroll_x, to, true); }

    Model& m;
    const Project* shown = nullptr;
    Lanes lanes;
    bool dirty = false, follow = true, fresh = true;
    te::MidiClip::Ptr opened;
    std::map<juce::String, std::unique_ptr<te::SmartThumbnail>> thumbs;  // by clip
    std::pair<double, double> loop_drawn{-1, -1};
    std::unique_ptr<Still> still;
    std::unique_ptr<Live> live;
    juce::Component header_box;
    std::vector<std::unique_ptr<Header>> headers;
    juce::ScrollBar bar_x{false}, bar_y{true};
    std::unique_ptr<Button> follow_back;
    std::unique_ptr<juce::FileChooser> chooser;
    void export_to(ExportJob job);
    std::unique_ptr<juce::AlertWindow> export_window;
    juce::Component export_box;  // a tick for each track
    std::vector<std::unique_ptr<juce::ToggleButton>> export_picks;
    std::unique_ptr<Exporting> exporting;
    double export_progress = 0;
    std::unique_ptr<Separating> separating;  // made with the first clip taken apart
    void separate(Separating::Into into);   // the selected clips of sound, or their stretch in the loop
};

}  // namespace f0craft::desk
