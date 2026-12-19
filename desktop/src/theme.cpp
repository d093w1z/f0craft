#include "theme.hpp"

#include "BinaryData.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>

namespace f0craft::desk {

namespace {
bool g_contrast = false;

struct Ok { double l, c, h, a = 1; };
using Palette = std::array<juce::Colour, std::size_t(Token::count)>;

Palette palette(bool hc) {
    const auto grey = [&](int i) -> Ok {
        static constexpr Ok dark[] = {{.17, .006, 260}, {.21, .006, 260}, {.25, .007, 260}, {.33, .009, 260}, {.42, .010, 260}, {.53, .011, 260}, {.72, .012, 260}, {.94, .005, 260}};
        static constexpr Ok high[] = {{.08, 0, 0}, {.12, 0, 0}, {.17, 0, 0}, {.62, 0, 0}, {.78, 0, 0}, {.70, 0, 0}, {.88, 0, 0}, {1, 0, 0}};
        return (hc ? high : dark)[i];
    };
    const Ok brass = hc ? Ok{.86, .16, 90} : Ok{.77, .14, 85}, cyan = hc ? Ok{.86, .12, 215} : Ok{.79, .11, 220}, rose = hc ? Ok{.76, .18, 10} : Ok{.68, .16, 10};
    const Ok select = hc ? Ok{.80, .15, 250} : Ok{.70, .14, 250}, green{.72, .17, 145}, red{.63, .22, 25};
    const auto faint = [](Ok c, double a) { return Ok{c.l, c.c, c.h, a}; };
    const Ok of[] = {
        grey(0), grey(1), {0, 0, 0, hc ? .4 : .16}, grey(2), grey(2), grey(3), grey(4), grey(5), hc ? grey(2) : grey(3), grey(7), grey(6), hc ? Ok{.85, .14, 55} : Ok{.78, .12, 50}, grey(0),
        select, faint(select, hc ? .25 : .16), faint(select, hc ? .2 : .14), {.97, 0, 0},
        {1, 0, 0, hc ? .35 : .14}, {1, 0, 0, hc ? .18 : .07}, {1, 0, 0, hc ? .08 : .03}, {1, 0, 0, hc ? .04 : .02},
        brass, cyan, rose, brass, cyan, rose, hc ? Ok{.85, .02, 260} : Ok{.62, .03, 260}, hc ? Ok{.95, 0, 0} : Ok{.86, .008, 260}, hc ? Ok{.05, 0, 0} : Ok{.20, .010, 260},
        red, green, green, {.82, .16, 90}, red};
    static_assert(std::size(of) == std::size_t(Token::count));
    Palette p;
    for (std::size_t i = 0; i < p.size(); ++i) p[i] = oklch(of[i].l, of[i].c, of[i].h, of[i].a);
    return p;
}
}  // namespace

juce::Colour oklch(double l, double c, double h, double alpha) {
    const double a = c * std::cos(h * M_PI / 180), b = c * std::sin(h * M_PI / 180);
    const double L = std::pow(l + .3963377774 * a + .2158037573 * b, 3), M = std::pow(l - .1055613458 * a - .0638541728 * b, 3), S = std::pow(l - .0894841775 * a - 1.2914855480 * b, 3);
    const auto out = [](double v) {
        v = std::clamp(v, 0.0, 1.0);
        return juce::uint8(std::lround(255 * (v <= .0031308 ? 12.92 * v : 1.055 * std::pow(v, 1 / 2.4) - .055)));
    };
    return juce::Colour(out(4.0767416621 * L - 3.3077115913 * M + .2309699292 * S), out(-1.2684380046 * L + 2.6097574011 * M - .3413193965 * S),
                        out(-.0041960863 * L - .7034186147 * M + 1.7076147010 * S), float(alpha));
}

juce::Colour colour(Token t) {
    static const Palette dark = palette(false), high = palette(true);
    return (g_contrast ? high : dark)[std::size_t(t)];
}
bool high_contrast() { return g_contrast; }
void set_high_contrast(bool on) { g_contrast = on; }
juce::Colour hovered(juce::Colour c) { return c.overlaidWith(juce::Colours::white.withAlpha(.05f)); }
juce::Colour pressed(juce::Colour c) { return c.overlaidWith(juce::Colours::black.withAlpha(.12f)); }

Lch part_swatch(const std::string& instrument, const std::string& id) {
    static const std::map<std::string, Lch> known = {{"vocals", {.641, .192, 358.4}}, {"guitar", {.647, .209, 143.8}}, {"bass", {.683, .15, 289.3}},
                                                     {"piano", {.652, .126, 172.7}},  {"other", {.661, .177, 43.7}},   {"harmonica", {.652, .126, 172.7}}};
    static constexpr Lch spare[] = {{.669, .17, 22.4}, {.652, .126, 172.7}, {.661, .177, 43.7}};
    if (const auto it = known.find(instrument); it != known.end()) return it->second;
    std::uint32_t h = 0;
    for (const char c : id) h = h * 31 + std::uint32_t(static_cast<unsigned char>(c));
    return spare[h % 3];
}
juce::Colour part_colour(Lch c, bool tint) { return tint ? oklch(.94, c.c * .4, c.h) : oklch(c.l + (g_contrast ? .12 : 0), c.c, c.h); }

juce::Font font(float rem, bool bold) {
    static const auto regular = juce::Typeface::createSystemTypefaceFor(BinaryData::AtkinsonHyperlegibleRegular_ttf, BinaryData::AtkinsonHyperlegibleRegular_ttfSize);
    static const auto strong = juce::Typeface::createSystemTypefaceFor(BinaryData::AtkinsonHyperlegibleBold_ttf, BinaryData::AtkinsonHyperlegibleBold_ttfSize);
    return juce::Font(juce::FontOptions(bold ? strong : regular).withPointHeight(kRem * rem));
}
float text_width(const juce::Font& f, const juce::String& s) { return juce::GlyphArrangement::getStringWidth(f, s); }

Look::Look() { recolour(); }
void Look::recolour() {
    setColourScheme({colour(Token::app), colour(Token::panel), colour(Token::raised), colour(Token::control_border), colour(Token::text), colour(Token::strong_button), colour(Token::text),
                     colour(Token::select), colour(Token::text)});
    setColour(juce::TextEditor::highlightColourId, colour(Token::select).withAlpha(.4f));
    setColour(juce::TextEditor::highlightedTextColourId, colour(Token::text));
    setColour(juce::TextEditor::textColourId, colour(Token::text));
    setColour(juce::CaretComponent::caretColourId, colour(Token::text));
    setColour(juce::ScrollBar::thumbColourId, colour(Token::border));
}
juce::Typeface::Ptr Look::getTypefaceForFont(const juce::Font& f) {
    return f.getTypefaceName() == juce::Font::getDefaultSansSerifFontName() ? font(1, f.isBold()).getTypefacePtr() : LookAndFeel_V4::getTypefaceForFont(f);
}

juce::Font Look::getComboBoxFont(juce::ComboBox& b) { return font(b.getHeight() > 28 ? 1.17f : 1); }
void Look::positionComboBoxText(juce::ComboBox& b, juce::Label& l) {
    l.setBounds(4, 0, b.getWidth() - 22, b.getHeight()), l.setFont(getComboBoxFont(b)), l.setMinimumHorizontalScale(1);
    l.setColour(juce::Label::textColourId, colour(Token::text));
}
void Look::drawComboBox(juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox& b) {
    const auto r = juce::Rectangle<float>(0, 0, float(w), float(h)).reduced(.5f);
    const float a = b.isEnabled() ? 1 : .4f;
    g.setColour(colour(Token::app)), g.fillRoundedRectangle(r, 4);
    g.setColour(colour(b.hasKeyboardFocus(true) ? Token::select : Token::control_border).withMultipliedAlpha(a)), g.drawRoundedRectangle(r, 4, b.hasKeyboardFocus(true) ? 2 : 1);
    juce::Path p;
    p.startNewSubPath(float(w) - 16, float(h) / 2 - 2), p.lineTo(float(w) - 12, float(h) / 2 + 2), p.lineTo(float(w) - 8, float(h) / 2 - 2);
    g.setColour(colour(Token::text).withMultipliedAlpha(a)), g.strokePath(p, juce::PathStrokeType(1.5f));
}
juce::PopupMenu::Options Look::getOptionsForComboBoxPopupMenu(juce::ComboBox& b, juce::Label&) {
    return juce::PopupMenu::Options().withTargetComponent(&b).withItemThatMustBeVisible(b.getSelectedId()).withInitiallySelectedItem(b.getSelectedId()).withMinimumWidth(b.getWidth()).withMaximumNumColumns(1);
}
void Look::drawPopupMenuBackgroundWithOptions(juce::Graphics& g, int w, int h, const juce::PopupMenu::Options&) {
    g.fillAll(colour(Token::raised)), g.setColour(colour(Token::border_strong)), g.drawRect(0, 0, w, h);
}
void Look::drawPopupMenuItem(juce::Graphics& g, const juce::Rectangle<int>& area, bool separator, bool active, bool lit, bool ticked, bool, const juce::String& text, const juce::String& keys,
                             const juce::Drawable*, const juce::Colour*) {
    if (separator) return g.setColour(colour(Token::border)), g.fillRect(area.reduced(6, 0).withSizeKeepingCentre(area.getWidth() - 12, 1));
    auto r = area.reduced(4, 0);
    if (lit && active) g.setColour(colour(Token::select_soft)), g.fillRoundedRectangle(r.toFloat(), 4);
    if (ticked) g.setColour(colour(Token::select)), g.fillRect(r.withWidth(2));
    r = r.reduced(10, 0);
    const float a = active ? 1 : .4f;
    g.setFont(font());
    if (keys.isNotEmpty()) {
        const int kw = int(text_width(font(.92f), keys)) + 10;
        const auto k = r.removeFromRight(kw).withSizeKeepingCentre(kw, 18).toFloat();
        g.setColour(colour(Token::border).withMultipliedAlpha(a)), g.drawRoundedRectangle(k.reduced(.5f), 3, 1);
        g.setColour(colour(Token::text).withMultipliedAlpha(a)), g.drawText(keys, k, juce::Justification::centred, false);
    }
    g.setColour(colour(Token::text).withMultipliedAlpha(a)), g.drawText(text, r, juce::Justification::centredLeft, true);
}
void Look::getIdealPopupMenuItemSize(const juce::String& text, bool separator, int, int& w, int& h) {
    if (separator) return w = 50, h = 9, void();
    // With its keys, which JUCE appends to the text it asks about.
    w = std::max(190, int(text_width(font(), text)) + 48), h = 28;
}
void Look::fillTextEditorBackground(juce::Graphics& g, int w, int h, juce::TextEditor& t) {
    if (t.getProperties().contains("bare")) return;
    g.setColour(colour(Token::app)), g.fillRoundedRectangle(juce::Rectangle<float>(0, 0, float(w), float(h)), 4);
}
void Look::drawTextEditorOutline(juce::Graphics& g, int w, int h, juce::TextEditor& t) {
    if (t.getProperties().contains("bare")) return;
    const bool on = t.hasKeyboardFocus(true);
    g.setColour(colour(on ? Token::select : Token::control_border).withMultipliedAlpha(t.isEnabled() ? 1 : .4f));
    g.drawRoundedRectangle(juce::Rectangle<float>(0, 0, float(w), float(h)).reduced(.5f), 4, on ? 2 : 1);
}
void Look::drawScrollbar(juce::Graphics& g, juce::ScrollBar&, int x, int y, int w, int h, bool vertical, int start, int size, bool over, bool down) {
    const auto r = vertical ? juce::Rectangle<int>(x, start, w, size) : juce::Rectangle<int>(start, y, size, h);
    g.setColour(colour(over || down ? Token::border_strong : Token::border)), g.fillRoundedRectangle(r.toFloat().reduced(2), 3);
}
void Look::drawLinearSlider(juce::Graphics& g, int x, int y, int w, int h, float pos, float, float, juce::Slider::SliderStyle, juce::Slider& s) {
    const float mid = float(y) + float(h) / 2;
    g.setColour(colour(Token::border)), g.fillRoundedRectangle(float(x), mid - 2, float(w), 4, 2);
    g.setColour(colour(Token::muted)), g.fillRoundedRectangle(float(x), mid - 2, pos - float(x), 4, 2);
    g.setColour(colour(s.hasKeyboardFocus(true) ? Token::select : Token::muted)), g.fillEllipse(pos - 6, mid - 6, 12, 12);
}
static juce::TextLayout tip(const juce::String& text) {
    juce::AttributedString a;
    a.append(text, font(), colour(Token::text));
    juce::TextLayout l;
    l.createLayoutWithBalancedLineLengths(a, 340);
    return l;
}
juce::Rectangle<int> Look::getTooltipBounds(const juce::String& text, juce::Point<int> at, juce::Rectangle<int> area) {
    const auto l = tip(text);
    const int w = int(l.getWidth()) + 18, h = int(l.getHeight()) + 12;
    return juce::Rectangle<int>(at.x > area.getCentreX() ? at.x - w - 4 : at.x + 14, at.y > area.getCentreY() ? at.y - h - 6 : at.y + 18, w, h).constrainedWithin(area);
}
void Look::drawTooltip(juce::Graphics& g, const juce::String& text, int w, int h) {
    g.fillAll(colour(Token::raised)), g.setColour(colour(Token::border_strong)), g.drawRect(0, 0, w, h);
    tip(text).draw(g, juce::Rectangle<float>(9, 6, float(w) - 14, float(h) - 10));
}

}  // namespace f0craft::desk
