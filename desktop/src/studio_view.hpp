// The Studio around the arrangement (the web Studio.tsx and its smaller files): transport, the list of
// songs, an import's page, and below the takes, the coach and the progress.
#pragma once

#include "arrangement.hpp"
#include "mixer_view.hpp"
#include "tracks_view.hpp"

namespace f0craft::desk {

struct Transport;
struct Drill;

class StudioView : public juce::Component, public juce::FileDragAndDropTarget {
public:
    explicit StudioView(Model& m);
    ~StudioView() override;
    void changed(int what);
    void frame();
    void resized() override;
    void paint(juce::Graphics& g) override;
    void paintOverChildren(juce::Graphics& g) override;

    // Rename or remove a song or a take.
    struct Editing { bool song; std::string id, name, placeholder; };
    std::function<void(Editing)> on_edit;

    Arrangement arrangement;
    TracksView tracks;  // the open project's

private:
    bool isInterestedInFileDrag(const juce::StringArray&) override { return !m.playing; }
    void fileDragEnter(const juce::StringArray&, int, int) override { dropping = true, repaint(); }
    void fileDragExit(const juce::StringArray&) override { dropping = false, repaint(); }
    void filesDropped(const juce::StringArray& files, int, int) override;
    void make_banner();
    void make_songs();
    void make_facts();
    void make_page();
    void make_tabs();
    void make_takes();
    void make_detail();
    void make_coach();
    void make_progress();
    void make_fit();
    const Import* shown_import() const;

    Model& m;
    std::unique_ptr<Transport> transport;
    Row banner{12, false};
    Text* banner_text = nullptr;
    std::unique_ptr<Drill> drill;

    Column songs{10, juce::BorderSize<int>(8, 10, 14, 10)};
    Scroll songs_scroll{songs};
    bool projects_tab = false;  // the list shows projects, not songs
    Row *head = nullptr;
    Field* find = nullptr;
    Column *list = nullptr, *facts = nullptr;

    Column page{14, juce::BorderSize<int>(0)};  // an import, or what to do first
    Scroll page_scroll{page};
    std::string page_shown;

    Row tabs{2, false};
    struct Sides : Group {  // the takes, and how the chosen one went
        Column *left = nullptr, *right = nullptr;
        int one(int w) const { return juce::jlimit(200, 260, w / 4); }
        int height_for(int w) override { return std::max(left->height_for(one(w)), right->height_for(w - one(w) - 24)); }
        void resized() override;
    };
    Column dock{12, juce::BorderSize<int>(12, 18, 12, 18)};
    Scroll dock_scroll{dock};
    Sides* sides = nullptr;
    Column *coach = nullptr, *progress = nullptr, *fit = nullptr;
    MixerView* mixer = nullptr;
    Project* mixer_shown = nullptr;
    bool dropping = false, table = false;
    int browser_w = 250;
};

}  // namespace f0craft::desk
