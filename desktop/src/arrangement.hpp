// Song study and the part's editor (the web Studio's Arrangement.tsx): the recording, sections, chords, a
// piano roll and tablature over one timeline; what you play, live over it; and an inspector.
#pragma once

#include "kit.hpp"
#include "model.hpp"
#include "sheet.hpp"
#include "timeline.hpp"

namespace f0craft::desk {

void draw_mark(juce::Graphics& g, juce::Rectangle<float> r, Mark m);  // of a note in a take: told apart by shape as well as colour
std::unique_ptr<Row> marks_legend(const std::string& first = {});

class Arrangement : public juce::Component {
public:
    explicit Arrangement(Model& m);
    ~Arrangement() override;

    void changed(int what);  // Model::What
    void frame();            // with every picture of the screen
    std::vector<Command> commands();
    bool key(const juce::KeyPress& k);  // when nothing with the focus wanted it
    bool can(juce::CommandID) const;     // of the actions with keys: those of the part
    std::string name(juce::CommandID) const;
    void act(juce::CommandID);
    void resized() override;
    void paint(juce::Graphics& g) override;
    // The roll on a MIDI clip of the open project instead of the library's part; null: back to the part.
    void use_clip(te::MidiClip* c);
    std::function<void()> on_close;  // back to the tracks
    void export_dialog();  // the part's notes as tab, note names, CSV, .f0c, MIDI or MusicXML
    void print();          // the tab in the browser, to print from there

    double paint_ms = 0, worst_ms = 0;  // of the roll, for --check
    int paints = 0;
    bool dirty() const { return !clip && sheet && sheet->can_undo() && !m.drill; }  // edits not saved

private:
    enum Kind { none, note, chord, section };
    struct Roll;
    struct Live;
    struct List;
    friend struct Roll;
    friend struct Live;
    friend struct List;

    // --- the draft and its history ---
    void use_part();
    void change(Draft next, const std::string& what);
    void back(int k);
    void forward(int k);
    void edited();  // the draft or the selection changed
    void edit_notes(const std::set<std::string>& ids, const std::string& what, const std::function<void(umds::Note&)>& how);
    void remove_selected();
    void copy_selected(bool cut);
    void paste_at_playhead();
    void quantize_selected();
    void legato_selected();
    std::set<std::string> picked_or_all() const;
    void choose(std::vector<std::string> ids, const std::string& primary = {});
    void pick(Kind k, const std::string& id);
    void save();
    void keep_draft();
    juce::File kept_file() const;
    bool locked() const { return !clip && (m.drill || !m.edit); }

    // --- geometry ---
    void measure();
    double end() const;
    Timeline line() const { return {pps, scroll_x, kHead, &lane_beats(), beat_len}; }
    float X(double t) const { return line().X(t); }
    double T(double px) const { return line().T(px); }
    float Y(double p) const { return float(top_h + (hi - p) * row - scroll_y); }
    int tab_top() const { return std::min(top_h + (hi - lo + 1) * row - scroll_y, view_h() - vel_h - tab_h); }
    int view_w() const;
    int view_h() const;
    double snap(double t, bool free = false) const;
    double grid_step() const { return beat_sec / (div ? div : 4); }
    void set_snap();
    std::string tab_of(int p) const;
    std::string name_of(int p) const;
    void zoom(double factor, double px = -1);
    void fit();
    void scroll_to(double x, double y, bool by_hand);
    void keep_rows(double t);
    void set_pps(double v);
    void follow_on(bool on);

    void make_toolbar();
    void make_inspector();
    void roll_again();  // draw the still picture again
    void discard();
    const std::vector<umds::Beat>& lane_beats() const;
    std::string part_label() const;
    std::vector<umds::Note> notes_now() const;
    int tab_format() const;  // ExportJob::Format of the instrument's tab, or of note names

    static constexpr int kHead = 156, kKeys = 34, kRuler = 26, kWave = 60, kSections = 26, kChords = 30, kInspector = 260;

    Model& m;
    std::shared_ptr<const Part> part;
    te::MidiClip::Ptr clip;
    std::unique_ptr<Sheet> sheet;
    std::shared_ptr<const Draft> draft;  // the sheet's, or a drag's on its way
    Notes sure;   // the draft without the hidden notes
    Notes faint;  // the notes of the clip's track out of the clip
    Kind sel_kind = none;
    std::string sel_id, status;
    std::vector<std::string> picked;
    double least_top = 1;  // the surest found note's confidence
    bool can_hide = false;

    double pps = 80;
    int vel_h = 0;  // the velocity lane under the roll; 0: closed
    int scroll_x = 0, scroll_y = 0, lo = 57, hi = 75, row = 18, top_h = 0, tab_h = 0, sec_top = 0, chord_top = 0, wave_h = 0, div = 1;
    bool lanes = true, tab_names = true, follow = true, follow_lost = false, fresh = true;
    std::string snap_name = "Auto";
    double beat_len = 0, beat_sec = 0.5;
    Trail trail;
    std::vector<double> last_heard;
    double last_heard_at = 0;
    int keeping = 0;
    bool was_running = false;
    std::string draft_song;
    juce::File draft_file;

    Row toolbar{8};
    Text* shown_count = nullptr;
    std::unique_ptr<Roll> roll;
    std::unique_ptr<Live> live;
    std::unique_ptr<List> list;
    bool listing = false;  // the list in place of the roll
    std::unique_ptr<juce::AlertWindow> ask;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::ScrollBar bar_x{false}, bar_y{true};
    std::unique_ptr<Button> follow_back;
    Column inspector_column{12, juce::BorderSize<int>(14)};
    Scroll inspector{inspector_column};
    struct Bars : juce::ScrollBar::Listener {
        Arrangement& a;
        explicit Bars(Arrangement& x) : a(x) {}
        void scrollBarMoved(juce::ScrollBar* b, double to) override { b == &a.bar_x ? a.scroll_to(to, a.scroll_y, true) : a.scroll_to(a.scroll_x, to, true); }
    } bars{*this};
};

}  // namespace f0craft::desk
