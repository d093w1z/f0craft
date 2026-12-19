// The pieces the window is made of, as in the web Studio's stylesheet: text, buttons, numbers to drag,
// choices, and rows and columns that lay them out.
#pragma once

#include "theme.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace f0craft::desk {

// Something that knows how big it wants to be.
struct Piece {
    virtual ~Piece() = default;
    virtual juce::Component& it() = 0;
    virtual int wanted_width() { return 60; }
    virtual int height_for(int /*width*/) { return 26; }
    bool grow = false;  // takes the room that is left in its row
    std::string id;     // to find it again, with the focus on it, after its column was made anew
};
template <class C> struct Is : Piece, C {
    using C::C;
    juce::Component& it() override { return *this; }
};
using Plain = Is<juce::Component>;

struct Run { std::string text; Token colour = Token::text; bool bold = false; float size = 0; };  // size 0: of the whole
struct Text : Plain {
    Text(std::vector<Run> runs, float size = 1, juce::Justification j = juce::Justification::topLeft) : runs_(std::move(runs)), size_(size), just_(j) { setInterceptsMouseClicks(false, false); }
    Text(const std::string& s, Token c = Token::text, float size = 1, bool bold = false) : Text(std::vector<Run>{{s, c, bold}}, size) {}
    void set(std::vector<Run> runs);
    void set(const std::string& s, Token c) { set({{s, c, runs_.empty() ? false : runs_[0].bold}}); }
    int wanted_width() override;
    int height_for(int w) override;
    void paint(juce::Graphics& g) override;
    int max_width = 10'000;
private:
    juce::AttributedString string() const;
    std::vector<Run> runs_;
    float size_;
    juce::Justification just_;
};

bool pointed();     // the last thing used was the mouse: then no focus ring is drawn
void keys_used();   // now it is the Tab key

struct Button : Is<juce::Button> {
    enum Kind { tool, primary, primary_small, danger, chip, tab, plain };
    Button(const std::string& label, std::function<void()> f, Kind k = tool);
    Button& tip(const std::string& s) { setTooltip(u8(s)), setTitle(getButtonText().isEmpty() ? u8(s) : getButtonText()); return *this; }
    Button& enabled(bool e) { setEnabled(e); return *this; }
    Button& lit(bool l) { if (l != on) on = l, repaint(); return *this; }
    void label(const std::string& s) { if (u8(s) != getButtonText()) setButtonText(u8(s)), setTitle(u8(s)), repaint(); }
    int wanted_width() override;
    int height_for(int) override;
    void paintButton(juce::Graphics& g, bool over, bool down) override;
    bool on = false, large = false, left = false;  // large: in the transport; left: its text begins at the left
    int side = 0;                                  // of a group: -1 first, 1 last, 2 between
    Token ink = Token::text;
    std::string keys;                                                  // shown after the label
    std::function<void(juce::Graphics&, juce::Rectangle<float>, juce::Colour)> icon;  // in place of a label
private:
    Kind kind_;
};

// A list's row: a button with whatever lines it has, and what its right button opens.
struct ListRow : Is<juce::Button> {
    ListRow(std::vector<Run> lines, bool on, std::function<void()> f);
    int wanted_width() override { return 200; }
    int height_for(int) override;
    void paintButton(juce::Graphics& g, bool over, bool down) override;
    void mouseDown(const juce::MouseEvent& e) override { if (e.mods.isPopupMenu()) { if (menu) menu(); } else juce::Button::mouseDown(e); }
    std::function<void()> menu, more;  // more: the ⋯ at its right
    std::string score;                 // large, at the right
    juce::Range<int> more_at() const { const int right = getWidth() - (score.empty() ? 4 : 44); return {right - 30, right + 4}; }
    double progress = -1;
private:
    std::vector<Run> lines_;
    bool on_;
};

// One control for every number: drag up or down (Shift for fine), the arrow keys and the wheel step it,
// double-click resets it, a click without a drag types it.
struct Value : Plain, juce::SettableTooltipClient {
    struct Range { double min, max, step, reset; };
    Value(const std::string& label, Range r, double v, std::function<std::string(double)> format, std::function<double(const std::string&)> parse, std::function<void(double)> change);
    void set(double v) { if (v != value_ && !dragging_) value_ = v, repaint(); }
    double value() const { return value_; }
    bool fill = false, large = false;
    int min_width = 72;
    int wanted_width() override;
    int height_for(int) override { return large ? 32 : 25; }
    void paint(juce::Graphics& g) override;
    void resized() override { if (field_) field_->setBounds(getLocalBounds()); }
    void mouseDown(const juce::MouseEvent& e) override;
    void mouseDrag(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent& e) override;
    void mouseDoubleClick(const juce::MouseEvent&) override { ++click_, change(range_.reset); }
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override;
    bool keyPressed(const juce::KeyPress& k) override;
    void focusGained(FocusChangeType) override { repaint(); }
    void focusLost(FocusChangeType) override { repaint(); }
    void enablementChanged() override { repaint(); }
private:
    void change(double v);
    void type();
    Range range_;
    double value_, from_ = 0;
    int last_y_ = 0, click_ = 0;
    bool dragging_ = false, moved_ = false;
    std::function<std::string(double)> format_;
    std::function<double(const std::string&)> parse_;
    std::function<void(double)> change_;
    std::unique_ptr<juce::TextEditor> field_;
};

struct Select : Is<juce::ComboBox> {
    Select(const std::string& label, int max = 340);
    void options(const std::vector<std::pair<std::string, std::string>>& o, const std::string& chosen);  // value, text
    std::function<void(const std::string&)> on_choose;
    bool large = false;
    int wanted_width() override;
    int height_for(int) override { return large ? 32 : 25; }
private:
    std::vector<std::pair<std::string, std::string>> options_;
    int max_;
};

struct Field : Is<juce::TextEditor> {
    Field(const std::string& label, const std::string& value, std::function<void(const std::string&)> done = {}, const std::string& hint = {});
    int wanted_width() override { return width; }
    int height_for(int) override { return 26; }
    std::string value() const { return getText().toStdString(); }
    int width = 110;
};

struct Slide : Is<juce::Slider> {
    Slide(const std::string& label, double min, double max, double step, double v);
    int wanted_width() override { return 124; }
    int height_for(int) override { return 20; }
};

struct Meter : Plain {  // a part of one
    explicit Meter(double v, int h = 5, bool wide = false) : v_(v), h_(h) { grow = wide, setInterceptsMouseClicks(false, false); }
    int wanted_width() override { return 46; }
    int height_for(int) override { return h_; }
    void paint(juce::Graphics& g) override;
private:
    double v_;
    int h_;
};
struct Rule : Plain {
    int wanted_width() override { return 10; }
    int height_for(int) override { return 1; }
    void paint(juce::Graphics& g) override { g.fillAll(colour(Token::border)); }
};
struct Space : Plain { Space() { grow = true, setInterceptsMouseClicks(false, false); } int wanted_width() override { return 0; } int height_for(int) override { return 1; } };
struct Swatch : Plain {
    explicit Swatch(juce::Colour c) : c_(c) { setInterceptsMouseClicks(false, false); }
    int wanted_width() override { return 10; }
    int height_for(int) override { return 10; }
    void paint(juce::Graphics& g) override { g.setColour(c_), g.fillRoundedRectangle(getLocalBounds().toFloat(), 2); }
    juce::Colour c_;
};
struct Custom : Plain, juce::SettableTooltipClient {  // drawn by whoever makes it
    Custom(int w, std::function<int(int)> height, std::function<void(juce::Graphics&, juce::Rectangle<int>)> draw) : w_(w), height_(std::move(height)), draw_(std::move(draw)) {}
    int wanted_width() override { return w_; }
    int height_for(int w) override { return height_(w); }
    void paint(juce::Graphics& g) override { draw_(g, getLocalBounds()); }
    std::function<void(juce::Point<int>)> hover;  // outside: -1, -1
    void mouseMove(const juce::MouseEvent& e) override { if (hover) hover(e.getPosition()); }
    void mouseExit(const juce::MouseEvent&) override { if (hover) hover({-1, -1}); }
private:
    int w_;
    std::function<int(int)> height_;
    std::function<void(juce::Graphics&, juce::Rectangle<int>)> draw_;
};

struct Group : Plain {
    template <class T> T& add(std::unique_ptr<T> p) { T& r = *p; addAndMakeVisible(r.it()), pieces.push_back(std::move(p)); return r; }
    template <class T, class... A> T& make(A&&... a) { return add(std::make_unique<T>(std::forward<A>(a)...)); }
    void clear();  // what is replaced may be the button whose click did it: it goes a moment later
    // Makes the contents anew, and gives the focus back to the piece that had it.
    void refill(const std::function<void()>& f);
    std::vector<std::unique_ptr<Piece>> pieces;
};
void place(Piece& p, juce::Rectangle<int> to);  // and lays out what is in it, also if its own size stays the same

struct Row : Group {  // left to right, and on to a next line when there is no room
    explicit Row(int gap = 8, bool wrap = true) : gap_(gap), wrap_(wrap) { setInterceptsMouseClicks(false, true); }
    int wanted_width() override;
    int height_for(int w) override { return layout(w, false); }
    void resized() override { layout(getWidth(), true); }
private:
    int layout(int w, bool apply);
    int gap_;
    bool wrap_;
};
struct Column : Group {  // top to bottom, each as wide as the column
    explicit Column(int gap = 8, juce::BorderSize<int> pad = juce::BorderSize<int>(0)) : gap_(gap), pad_(pad) { setInterceptsMouseClicks(false, true); }
    int wanted_width() override;
    int height_for(int w) override;
    void resized() override;
    int max_width = 10'000;
private:
    int gap_;
    juce::BorderSize<int> pad_;
};
struct Scroll : juce::Viewport {  // a column that scrolls
    explicit Scroll(Column& c) : column(c) { setViewedComponent(&c, false), setScrollBarsShown(true, false); }
    void fit();  // after the column changed
    void resized() override { juce::Viewport::resized(), fit(); }
    Column& column;
};

struct Command;                                         // model.hpp
void open_menu(const std::vector<Command>& entries);  // where the mouse is; one without a label is a line

// Two or three buttons as one.
std::unique_ptr<Row> group(std::vector<std::unique_ptr<Button>> buttons);
std::unique_ptr<Row> keyed(const std::string& s);  // "[Del] remove", with the keys drawn as keys
std::unique_ptr<Row> labelled(const std::string& label, std::unique_ptr<Piece> p, int gap = 8);

}  // namespace f0craft::desk
