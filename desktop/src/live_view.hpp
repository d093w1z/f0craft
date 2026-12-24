// The Live view, read from a distance while playing, and the Setup view (the web App.tsx and draw.ts).
#pragma once

#include "kit.hpp"
#include "model.hpp"

#include <deque>

namespace f0craft::desk {

juce::Colour state_colour(const std::string& state);  // of a heard pitch
std::string port_label(const std::string& port);      // the device's name

class LiveView : public juce::Component {
public:
    explicit LiveView(Model& m);
    void frame();  // always: the last seconds are kept while another view is shown
    void changed(int what);
    void resized() override;
    void paint(juce::Graphics& g) override;

private:
    struct Point { double t; std::optional<double> y; std::string state, hole; };  // y: MIDI, or cents below the reed
    struct Bar { int note; double on; std::optional<double> off; std::vector<std::pair<double, double>> bend; };  // bend: the pitch wheel from its first move
    void draw_readout(juce::Graphics& g, juce::Rectangle<float> r);
    void draw_pitch(juce::Graphics& g, juce::Rectangle<float> r);
    void draw_bends(juce::Graphics& g, juce::Rectangle<float> r);
    void draw_keyboard(juce::Graphics& g, juce::Rectangle<float> r);
    void draw_harp(juce::Graphics& g, juce::Rectangle<float> r);
    void draw_fretboard(juce::Graphics& g, juce::Rectangle<float> r);
    std::string hint() const;

    Model& m;
    std::string kind, key;
    std::deque<Point> pitch, cents;
    std::map<std::pair<double, int>, Bar> bars;
    std::vector<Telemetry::Key> keys;  // held, or pressed since the last picture
    std::string chord;
    double chord_on = 0, last_at = -1, now = 0, centre = 64;
    juce::Rectangle<int> left_, scope_, map_, hint_;
};

class SetupView : public juce::Viewport {
public:
    explicit SetupView(Model& m);
    std::function<void()> on_theme;
    std::function<void(bool recording)> on_start;  // the Welcome block's last step: the Studio, and a new recording if asked
    void frame();
    void resized() override;
    void refill();
    bool keyPressed(const juce::KeyPress& k) override;  // the new key of the action being changed
private:
    juce::CommandID changing = 0;
    std::string warning;
    struct Columns : Group {
        int height_for(int w) override { return layout(w, false); }
        void resized() override { layout(getWidth(), true); }
        int layout(int w, bool apply);
    } all;
    Model& m;
    std::string shown;  // what the engine said when it was made
};

}  // namespace f0craft::desk
