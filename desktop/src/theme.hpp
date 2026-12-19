// The look of the web Studio (ui/src/index.css, theme.ts): its colours, its font, and JUCE's own controls in them.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <string>

namespace f0craft::desk {

enum class Token { app, panel, row_black, raised, lane, border, border_strong, control_border, strong_button, text, muted, error, on_light, select, select_soft, loop, playhead,
                   grid_bar, grid_beat, grid_sub, grid_shade, stable, vibrato, bend, on, early, late, wave, key_white, key_black, record, play, meter_ok, meter_warn, meter_clip, count };

juce::Colour oklch(double l, double c, double h, double alpha = 1);
juce::Colour colour(Token t);  // in the theme chosen: read it when drawing, don't keep it
bool high_contrast();
void set_high_contrast(bool on);
juce::Colour hovered(juce::Colour c);
juce::Colour pressed(juce::Colour c);

// A part's own colour: header (the base) or a pale tint of it.
struct Lch { double l, c, h; };
Lch part_swatch(const std::string& instrument, const std::string& id);
juce::Colour part_colour(Lch c, bool tint = false);

constexpr float kRem = 12;  // the size of ordinary text; everything grows with the interface's size
juce::Font font(float rem = 1, bool bold = false);
float text_width(const juce::Font& f, const juce::String& s);

inline juce::String u8(const char* s) { return juce::String::fromUTF8(s); }
inline juce::String u8(const std::string& s) { return juce::String::fromUTF8(s.data(), int(s.size())); }

struct Look : juce::LookAndFeel_V4 {
    Look();
    void recolour();  // after the theme changed

    juce::Typeface::Ptr getTypefaceForFont(const juce::Font& f) override;
    juce::Font getComboBoxFont(juce::ComboBox& b) override;
    void positionComboBoxText(juce::ComboBox& b, juce::Label& l) override;
    void drawComboBox(juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox& b) override;
    juce::PopupMenu::Options getOptionsForComboBoxPopupMenu(juce::ComboBox& b, juce::Label& l) override;
    juce::Font getPopupMenuFont() override { return font(); }
    void drawPopupMenuBackgroundWithOptions(juce::Graphics& g, int w, int h, const juce::PopupMenu::Options&) override;
    void drawPopupMenuItem(juce::Graphics& g, const juce::Rectangle<int>& area, bool separator, bool active, bool lit, bool ticked, bool sub, const juce::String& text,
                           const juce::String& keys, const juce::Drawable*, const juce::Colour*) override;
    void getIdealPopupMenuItemSize(const juce::String& text, bool separator, int standard, int& w, int& h) override;
    int getPopupMenuBorderSizeWithOptions(const juce::PopupMenu::Options&) override { return 5; }
    void fillTextEditorBackground(juce::Graphics& g, int w, int h, juce::TextEditor& t) override;
    void drawTextEditorOutline(juce::Graphics& g, int w, int h, juce::TextEditor& t) override;
    int getDefaultScrollbarWidth() override { return 10; }
    void drawScrollbar(juce::Graphics& g, juce::ScrollBar& b, int x, int y, int w, int h, bool vertical, int start, int size, bool over, bool down) override;
    void drawLinearSlider(juce::Graphics& g, int x, int y, int w, int h, float pos, float, float, juce::Slider::SliderStyle, juce::Slider& s) override;
    int getSliderThumbRadius(juce::Slider&) override { return 7; }
    juce::Rectangle<int> getTooltipBounds(const juce::String& text, juce::Point<int> at, juce::Rectangle<int> area) override;
    void drawTooltip(juce::Graphics& g, const juce::String& text, int w, int h) override;
};

}  // namespace f0craft::desk
