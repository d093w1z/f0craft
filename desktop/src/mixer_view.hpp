// The mixer, in the dock: a strip for each track of the project and one for the master, with its effects,
// pan, mute and solo, volume and meter. The tracks' headers and the strips read the same values.
#pragma once

#include "kit.hpp"
#include "project.hpp"

namespace f0craft::desk {

class MixerView : public Plain, juce::ValueTree::Listener {
public:
    MixerView();
    ~MixerView() override;
    void use(Project* p);  // null: none
    void frame();          // with every picture of the screen: the meters, and what changed
    int height_for(int) override { return 320; }
    int wanted_width() override { return 200; }
    void resized() override;
    void paint(juce::Graphics& g) override;

    struct Strip;
    std::vector<std::unique_ptr<Strip>> strips;  // the master last
    int meter_paints = 0;
    void open_window(te::Plugin::Ptr p);  // the plugin's own, if it has one

private:
    void refresh();
    void valueTreePropertyChanged(juce::ValueTree& t, const juce::Identifier&) override;
    void valueTreeChildAdded(juce::ValueTree&, juce::ValueTree&) override { dirty_ = true; }
    void valueTreeChildRemoved(juce::ValueTree&, juce::ValueTree&, int) override { dirty_ = true; }
    void valueTreeChildOrderChanged(juce::ValueTree&, int, int) override { dirty_ = true; }

    Project* p_ = nullptr;
    juce::ValueTree state_;  // its edit's
    std::vector<te::AudioTrack*> tracks_;
    juce::Viewport scroll_;
    juce::Component row_;
    bool dirty_ = false;
    std::vector<std::unique_ptr<juce::DocumentWindow>> windows_;
};

}  // namespace f0craft::desk
