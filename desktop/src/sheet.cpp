#include "sheet.hpp"

#include "project.hpp"

#include <algorithm>
#include <map>
#include <set>

namespace f0craft::desk {

namespace {

void by_start(Notes& n) { std::stable_sort(n.begin(), n.end(), [](const auto& a, const auto& b) { return a->start_sec < b->start_sec; }); }

// A part of the library: the draft and a history of drafts.
class PartSheet : public Sheet {
public:
    explicit PartSheet(Draft d) : cur(std::make_shared<Draft>(std::move(d))) {}
    std::shared_ptr<const Draft> now() override { return cur; }
    void change(Draft next, const std::string& what) override {
        by_start(next.notes);
        undo.push_back({cur, what});
        if (undo.size() > 100) undo.erase(undo.begin());
        redo.clear(), cur = std::make_shared<Draft>(std::move(next));
    }
    void back(int k) override { for (; k > 0 && !undo.empty(); --k) redo.push_back({cur, undo.back().what}), cur = undo.back().d, undo.pop_back(); }
    void forward(int k) override { for (; k > 0 && !redo.empty(); --k) undo.push_back({cur, redo.back().what}), cur = redo.back().d, redo.pop_back(); }
    std::vector<std::string> undo_steps() const override { return steps(undo); }
    std::vector<std::string> redo_steps() const override { return steps(redo); }
    bool can_undo() const override { return !undo.empty(); }
    bool can_redo() const override { return !redo.empty(); }

private:
    struct Step { std::shared_ptr<const Draft> d; std::string what; };  // the draft before a change, and what the change was
    static std::vector<std::string> steps(const std::vector<Step>& s) {
        std::vector<std::string> v;
        for (auto it = s.rbegin(); it != s.rend(); ++it) v.push_back(it->what);
        return v;
    }
    std::shared_ptr<const Draft> cur;
    std::vector<Step> undo, redo;
};

// A MIDI clip: read from the Edit whenever its track changed, written to it a step at a time.
class ClipSheet : public Sheet, juce::ValueTree::Listener {
public:
    ClipSheet(te::MidiClip& c, double b) : clip(&c), bpm(b) {
        if (auto* t = c.getTrack()) watched = t->state;
        watched.addListener(this);
    }
    ~ClipSheet() override { watched.removeListener(this); }

    std::shared_ptr<const Draft> now() override {
        if (stale || !cur) read();
        return cur;
    }
    void change(Draft next, const std::string& what) override {
        now();
        auto& um = um_();
        um.beginNewTransaction(what);
        auto list = clip->getSequence().state;
        std::set<const umds::Note*> kept;
        for (const auto& n : next.notes) kept.insert(n.get());
        for (const auto& [n, tree] : trees) if (!kept.contains(n)) list.removeChild(tree, &um);
        const double from = clip->getContentStartBeat().inBeats();
        for (const auto& n : next.notes) {
            if (trees.contains(n.get())) continue;
            auto tree = te::createValueTree(te::IDs::NOTE, te::IDs::p, n->pitch_midi, te::IDs::b, n->start_sec * bpm / 60 - from, te::IDs::l, n->duration_sec * bpm / 60,
                                            te::IDs::v, n->velocity.value_or(90), te::IDs::c, 0);
            te::MidiNote note(tree);
            put_details(note, *n);
            list.addChild(tree, -1, &um);
        }
        um.beginNewTransaction();
        stale = true;
    }
    void back(int k) override { for (; k > 0 && um_().canUndo(); --k) um_().undo(); }
    void forward(int k) override { for (; k > 0 && um_().canRedo(); --k) um_().redo(); }
    std::vector<std::string> undo_steps() const override { return named(um_().getUndoDescriptions()); }
    std::vector<std::string> redo_steps() const override { return named(um_().getRedoDescriptions()); }
    bool can_undo() const override { return um_().canUndo(); }
    bool can_redo() const override { return um_().canRedo(); }
    Notes others() override { now(); return faint; }

private:
    juce::UndoManager& um_() const { return clip->edit.getUndoManager(); }
    static std::vector<std::string> named(const juce::StringArray& s) {
        std::vector<std::string> v;
        for (const auto& x : s) v.push_back(x.isEmpty() ? "Edit" : x.toStdString());
        return v;
    }
    Notes notes_of(te::MidiClip& c, std::map<const umds::Note*, juce::ValueTree>* where) const {
        Notes v;
        const double from = c.getContentStartBeat().inBeats();
        for (auto* n : c.getSequence().getNotes()) {
            auto x = std::make_shared<const umds::Note>(note_of(*n, from, bpm));
            if (where) (*where)[x.get()] = n->state;
            v.push_back(std::move(x));
        }
        by_start(v);
        return v;
    }
    void read() {
        trees.clear(), faint.clear();
        auto d = std::make_shared<Draft>();
        d->notes = notes_of(*clip, &trees);
        if (auto* t = dynamic_cast<te::ClipTrack*>(clip->getTrack()))
            for (auto* c : t->getClips())
                if (auto* m = dynamic_cast<te::MidiClip*>(c); m && m != clip.get())
                    for (auto& n : notes_of(*m, nullptr)) faint.push_back(std::move(n));
        by_start(faint);
        cur = std::move(d), stale = false;
    }
    void valueTreePropertyChanged(juce::ValueTree&, const juce::Identifier&) override { stale = true; }
    void valueTreeChildAdded(juce::ValueTree&, juce::ValueTree&) override { stale = true; }
    void valueTreeChildRemoved(juce::ValueTree&, juce::ValueTree&, int) override { stale = true; }
    void valueTreeChildOrderChanged(juce::ValueTree&, int, int) override { stale = true; }

    te::MidiClip::Ptr clip;
    double bpm;
    juce::ValueTree watched;
    bool stale = true;
    std::shared_ptr<const Draft> cur;
    std::map<const umds::Note*, juce::ValueTree> trees;  // of cur's notes
    Notes faint;
};

}  // namespace

std::unique_ptr<Sheet> part_sheet(Draft d) { return std::make_unique<PartSheet>(std::move(d)); }
std::unique_ptr<Sheet> clip_sheet(te::MidiClip& c, double bpm) { return std::make_unique<ClipSheet>(c, bpm); }

}  // namespace f0craft::desk
