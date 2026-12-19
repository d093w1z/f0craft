#include "kit.hpp"

#include "model.hpp"

#include <algorithm>
#include <cmath>

namespace f0craft::desk {

namespace {
struct Pointer : juce::MouseListener {
    Pointer() { juce::Desktop::getInstance().addGlobalMouseListener(this); }
    void mouseDown(const juce::MouseEvent& e) override {
        used = true;
        // A click elsewhere ends typing.
        auto* f = juce::Component::getCurrentlyFocusedComponent();
        if (auto* t = dynamic_cast<juce::TextEditor*>(f); t && e.eventComponent != t && !t->isParentOf(e.eventComponent)) juce::Component::unfocusAllComponents();
    }
    bool used = false;
};
Pointer& pointer() { static auto* p = new Pointer; return *p; }  // as long as the program
void ring(juce::Graphics& g, juce::Rectangle<float> r, float radius = 4) { g.setColour(colour(Token::select)), g.drawRoundedRectangle(r.reduced(1), radius, 2); }
}  // namespace
bool pointed() { return pointer().used; }
void keys_used() { pointer().used = false; }

// --- text ---
void Text::set(std::vector<Run> runs) {
    const auto same = [](const Run& a, const Run& b) { return a.text == b.text && a.colour == b.colour && a.bold == b.bold && a.size == b.size; };
    if (runs.size() == runs_.size() && std::equal(runs.begin(), runs.end(), runs_.begin(), same)) return;
    runs_ = std::move(runs), repaint();
}
juce::AttributedString Text::string() const {
    juce::AttributedString a;
    for (const auto& r : runs_) a.append(u8(r.text), font(r.size > 0 ? r.size : size_, r.bold), colour(r.colour));
    a.setJustification(just_), a.setLineSpacing(size_ > 1.5f ? 0 : kRem * size_ * .12f);
    return a;
}
int Text::wanted_width() {
    float w = 0;
    for (const auto& r : runs_) w += text_width(font(r.size > 0 ? r.size : size_, r.bold), u8(r.text));
    return std::min(max_width, int(std::ceil(w)) + 2);
}
int Text::height_for(int w) {
    juce::TextLayout l;
    l.createLayout(string(), float(std::max(20, std::min(w, max_width))));
    return std::max(int(kRem * size_ * 1.4f), int(std::ceil(l.getHeight())));
}
void Text::paint(juce::Graphics& g) {
    juce::TextLayout l;
    l.createLayout(string(), float(std::min(getWidth(), max_width)));
    l.draw(g, getLocalBounds().toFloat().withTrimmedTop(std::max(0.0f, (float(getHeight()) - l.getHeight()) / 2)));
}

// --- buttons ---
Button::Button(const std::string& label, std::function<void()> f, Kind k) : Is(u8(label)), kind_(k) {
    setButtonText(u8(label)), setTitle(u8(label)), id = label;
    onClick = std::move(f), setMouseClickGrabsKeyboardFocus(false), setMouseCursor(juce::MouseCursor::PointingHandCursor);
}
int Button::wanted_width() {
    const int pad = kind_ == primary ? 36 : kind_ == primary_small || kind_ == chip ? 26 : kind_ == tab ? 30 : 22;
    if (icon) return 38;
    int w = int(std::ceil(text_width(font(large ? 1.17f : 1, kind_ == primary || kind_ == primary_small || kind_ == tab), getButtonText()))) + pad;
    if (!keys.empty()) w += int(text_width(font(.92f), u8(keys))) + 16;
    if (kind_ == chip && on) w += 14;
    return w;
}
int Button::height_for(int) { return large ? 32 : kind_ == primary ? 32 : kind_ == chip ? 24 : kind_ == tab ? 30 : 26; }
void Button::paintButton(juce::Graphics& g, bool over, bool down) {
    const float a = isEnabled() ? 1 : .4f;
    auto r = getLocalBounds().toFloat();
    const bool strong = kind_ == primary || kind_ == primary_small;
    const auto shape = [&](juce::Rectangle<float> b, float radius) {
        juce::Path p;
        const bool l = side == 0 || side == -1, e = side == 0 || side == 1;
        p.addRoundedRectangle(b.getX(), b.getY(), b.getWidth(), b.getHeight(), radius, radius, l, e, l, e);
        return p;
    };
    if (kind_ == tool || kind_ == danger || strong) {
        auto back = on ? colour(Token::panel).overlaidWith(colour(Token::select_soft)) : colour(strong ? Token::strong_button : Token::panel);
        if (isEnabled() && down) back = pressed(back);
        else if (isEnabled() && over) back = hovered(back);
        const auto p = shape(r.reduced(.5f), 4);
        g.setColour(back.withMultipliedAlpha(strong ? a : 1)), g.fillPath(p);
        g.setColour(colour(on ? Token::select : strong ? Token::border_strong : Token::control_border).withMultipliedAlpha(a)), g.strokePath(p, juce::PathStrokeType(1));
    } else if (kind_ == chip) {
        if (over) g.setColour(hovered(colour(Token::raised))), g.fillRoundedRectangle(r.reduced(.5f), r.getHeight() / 2);
        g.setColour(colour(ink == Token::error ? Token::error : Token::border)), g.drawRoundedRectangle(r.reduced(.5f), r.getHeight() / 2, 1);
    } else if (kind_ == tab) {
        if (on) g.setColour(colour(Token::select)), g.fillRect(r.removeFromBottom(2));
    } else if (over) g.setColour(hovered(colour(Token::panel))), g.fillRoundedRectangle(r, 4);

    auto c = colour(kind_ == danger ? Token::error : (kind_ == chip && ink == Token::text) || (kind_ == tab && !on && !over) ? Token::muted : ink).withMultipliedAlpha(a);
    if (icon) icon(g, getLocalBounds().toFloat().withSizeKeepingCentre(13, 13), c);
    else {
        auto b = getLocalBounds();
        if (left) b.removeFromLeft(10);
        const auto f = font(large ? 1.17f : 1, strong || kind_ == tab);
        const int kw = keys.empty() ? 0 : int(text_width(font(.92f), u8(keys))) + 10;
        const int tw = int(std::ceil(text_width(f, getButtonText())));
        if (!left) b = b.withSizeKeepingCentre(std::min(b.getWidth(), tw + 2 + (kw ? kw + 6 : 0) + (kind_ == chip && on ? 14 : 0)), b.getHeight());
        if (kind_ == chip && on) g.setColour(colour(Token::play)), g.fillEllipse(b.removeFromLeft(14).toFloat().withSizeKeepingCentre(7, 7).translated(-3, 0));
        if (kw) {
            const auto k = b.removeFromRight(kw).withSizeKeepingCentre(kw, 17).toFloat();
            g.setColour(colour(Token::border).withMultipliedAlpha(a)), g.drawRoundedRectangle(k.reduced(.5f), 3, 1);
            g.setColour(colour(Token::text).withMultipliedAlpha(a)), g.setFont(font(.92f)), g.drawText(u8(keys), k, juce::Justification::centred, false);
        }
        g.setColour(c), g.setFont(f), g.drawText(getButtonText(), b, left ? juce::Justification::centredLeft : juce::Justification::centredLeft, true);
    }
    if (hasKeyboardFocus(false) && !pointed()) ring(g, getLocalBounds().toFloat());
}

ListRow::ListRow(std::vector<Run> lines, bool on, std::function<void()> f) : Is(lines.empty() ? juce::String() : u8(lines[0].text)), lines_(std::move(lines)), on_(on) {
    setTitle(getButtonText()), id = getButtonText().toStdString();
    onClick = [this, f] {
        if (more && more_at().contains(getMouseXYRelative().x) && pointed()) return more();
        if (f) f();
    };
    setMouseClickGrabsKeyboardFocus(false);
}
int ListRow::height_for(int) { return 12 + 17 * int(lines_.size()) + (progress >= 0 ? 7 : 0); }
void ListRow::paintButton(juce::Graphics& g, bool over, bool) {
    auto r = getLocalBounds();
    const float a = isEnabled() ? 1 : .4f;
    if (on_) g.setColour(colour(Token::raised)), g.fillRoundedRectangle(r.toFloat(), 4), g.setColour(colour(Token::select)), g.fillRect(r.withWidth(3));
    else if (over && isEnabled()) g.setColour(hovered(colour(Token::panel))), g.fillRoundedRectangle(r.toFloat(), 4);
    r = r.reduced(10, 6);
    if (!score.empty()) g.setColour(colour(Token::text).withMultipliedAlpha(a)), g.setFont(font(1.4f, true)), g.drawText(u8(score), r.removeFromRight(34), juce::Justification::centredRight, false);
    if (more) {
        const auto m = r.removeFromRight(24).translated(score.empty() ? 6 : 0, 0);
        if ((over || on_) && isEnabled()) {
            const bool there = over && more_at().contains(getMouseXYRelative().x);
            g.setColour(colour(there ? Token::text : Token::muted));
            for (int i = -1; i <= 1; ++i) g.fillEllipse(float(m.getCentreX() + 5 * i) - 1.5f, float(m.getCentreY()) - 1.5f, 3, 3);
        }
    }
    for (std::size_t i = 0; i < lines_.size(); ++i) {
        g.setColour(colour(lines_[i].colour).withMultipliedAlpha(a)), g.setFont(font(i ? .92f : 1, lines_[i].bold));
        g.drawText(u8(lines_[i].text), r.removeFromTop(17), juce::Justification::centredLeft, true);
    }
    if (progress >= 0) {
        const auto bar = r.removeFromBottom(3).toFloat();
        g.setColour(colour(Token::app)), g.fillRoundedRectangle(bar, 1.5f), g.setColour(colour(Token::text)), g.fillRoundedRectangle(bar.withWidth(bar.getWidth() * float(progress)), 1.5f);
    }
    if (hasKeyboardFocus(false) && !pointed()) ring(g, getLocalBounds().toFloat());
}

// --- numbers ---
Value::Value(const std::string& label, Range r, double v, std::function<std::string(double)> format, std::function<double(const std::string&)> parse, std::function<void(double)> change)
    : range_(r), value_(v), format_(std::move(format)), parse_(std::move(parse)), change_(std::move(change)) {
    id = label, setTitle(u8(label)), setWantsKeyboardFocus(true), setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
    setTooltip(u8(label + ": drag up or down, Shift for fine; double-click resets; click to type"));
}
int Value::wanted_width() { return std::max(min_width, int(text_width(font(large ? 1.17f : 1), u8(format_(value_)))) + 18); }
void Value::paint(juce::Graphics& g) {
    const auto r = getLocalBounds().toFloat().reduced(.5f);
    const float a = isEnabled() ? 1 : .5f;
    g.setColour(colour(Token::panel)), g.fillRoundedRectangle(r, 4);
    if (fill) {
        juce::Graphics::ScopedSaveState s(g);
        g.reduceClipRegion(getLocalBounds().withWidth(int(std::lround(double(getWidth()) * (value_ - range_.min) / (range_.max - range_.min)))));
        g.setColour(colour(Token::select_soft)), g.fillRoundedRectangle(r, 4);
    }
    g.setColour(colour(isEnabled() && isMouseOver() ? Token::muted : Token::control_border).withMultipliedAlpha(a)), g.drawRoundedRectangle(r, 4, 1);
    g.setColour(colour(Token::text).withMultipliedAlpha(a)), g.setFont(font(large ? 1.17f : 1)), g.drawText(u8(format_(value_)), getLocalBounds(), juce::Justification::centred, false);
    if (hasKeyboardFocus(false) && !pointed()) ring(g, getLocalBounds().toFloat());
}
void Value::change(double v) {
    if (!std::isfinite(v) || !isEnabled()) return;
    v = std::clamp(range_.min + std::round((v - range_.min) / range_.step) * range_.step, range_.min, range_.max);
    v = std::round(v * 1e6) / 1e6;
    if (v == value_) return;
    value_ = v, repaint(), change_(v);
}
void Value::mouseDown(const juce::MouseEvent& e) { if (isEnabled() && e.mods.isLeftButtonDown()) dragging_ = true, moved_ = false, from_ = value_, last_y_ = e.y, ++click_; }
void Value::mouseDrag(const juce::MouseEvent& e) {
    if (!dragging_) return;
    if (std::abs(e.getDistanceFromDragStartY()) > 3) moved_ = true;
    from_ += double(last_y_ - e.y) * (range_.max - range_.min) / (e.mods.isShiftDown() ? 1000 : 200), last_y_ = e.y;
    if (moved_) change(from_);
}
void Value::mouseUp(const juce::MouseEvent&) {
    if (!std::exchange(dragging_, false) || moved_) return;
    juce::Timer::callAfterDelay(250, [self = juce::Component::SafePointer<Value>(this), n = click_] { if (self && self->click_ == n) self->type(); });
}
void Value::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) {
    if (hasKeyboardFocus(false) && isEnabled()) change(value_ + (w.deltaY > 0 ? range_.step : -range_.step));
    else juce::Component::mouseWheelMove(e, w);
}
bool Value::keyPressed(const juce::KeyPress& k) {
    if (!isEnabled()) return false;
    const int c = k.getKeyCode();
    if (c == juce::KeyPress::upKey || c == juce::KeyPress::rightKey) return change(value_ + range_.step), true;
    if (c == juce::KeyPress::downKey || c == juce::KeyPress::leftKey) return change(value_ - range_.step), true;
    if (c == juce::KeyPress::pageUpKey) return change(value_ + 10 * range_.step), true;
    if (c == juce::KeyPress::pageDownKey) return change(value_ - 10 * range_.step), true;
    if (c == juce::KeyPress::homeKey) return change(range_.min), true;
    if (c == juce::KeyPress::endKey) return change(range_.max), true;
    if (c == juce::KeyPress::returnKey) return type(), true;
    if (c == juce::KeyPress::deleteKey || c == juce::KeyPress::backspaceKey) return change(range_.reset), true;
    return false;
}
void Value::type() {
    if (field_) return;
    field_ = std::make_unique<juce::TextEditor>();
    addAndMakeVisible(*field_), field_->setBounds(getLocalBounds()), field_->setFont(font(large ? 1.17f : 1)), field_->setJustification(juce::Justification::centred);
    field_->setText(u8(format_(value_)), false), field_->selectAll(), field_->grabKeyboardFocus();
    const auto end = [this](bool keep) {  // later: the field calls this itself
        juce::MessageManager::callAsync([self = juce::Component::SafePointer<Value>(this), keep] {
            if (!self || !self->field_) return;
            const auto s = self->field_->getText().toStdString();
            self->field_.reset();
            if (keep) self->change(self->parse_(s));
        });
    };
    field_->onReturnKey = [end] { end(true); }, field_->onFocusLost = [end] { end(true); }, field_->onEscapeKey = [end] { end(false); };
}

// --- choices, fields ---
Select::Select(const std::string& label, int max) : max_(max) {
    id = label, setTitle(u8(label)), setMouseClickGrabsKeyboardFocus(false), setWantsKeyboardFocus(true);
    onChange = [this] { if (const int i = getSelectedId() - 1; i >= 0 && on_choose) on_choose(options_[std::size_t(i)].first); };
}
void Select::options(const std::vector<std::pair<std::string, std::string>>& o, const std::string& chosen) {
    if (o != options_) {
        options_ = o, clear(juce::dontSendNotification);
        for (std::size_t i = 0; i < o.size(); ++i) addItem(u8(o[i].second), int(i) + 1);
    }
    int at = 0;
    for (std::size_t i = 0; i < o.size(); ++i) if (o[i].first == chosen) at = int(i) + 1;
    if (at != getSelectedId()) setSelectedId(at, juce::dontSendNotification);
}
int Select::wanted_width() {
    float w = 40;
    for (const auto& o : options_) w = std::max(w, text_width(font(large ? 1.17f : 1), u8(o.second)));
    return std::min(max_, int(w) + 36);
}
Field::Field(const std::string& label, const std::string& v, std::function<void(const std::string&)> done, const std::string& hint) {
    id = label, setTitle(u8(label)), setFont(font()), setText(u8(v), false), setJustification(juce::Justification::centredLeft), setSelectAllWhenFocused(true), setIndents(7, 2);
    setTextToShowWhenEmpty(u8(hint), colour(Token::muted)), setEscapeAndReturnKeysConsumed(true);
    if (!done) return;
    onFocusLost = [this, done, v] { if (value() != v) juce::MessageManager::callAsync([done, now = value()] { done(now); }); };
    onReturnKey = [] { juce::Component::unfocusAllComponents(); };
    onEscapeKey = [this, v] { setText(u8(v), false), juce::Component::unfocusAllComponents(); };
}
Slide::Slide(const std::string& label, double min, double max, double step, double v) : Is(juce::Slider::LinearHorizontal, juce::Slider::NoTextBox) {
    id = label, setTitle(u8(label)), setRange(min, std::max(max, min + step), step), setValue(v, juce::dontSendNotification), setWantsKeyboardFocus(true), setMouseClickGrabsKeyboardFocus(false);
}
void Meter::paint(juce::Graphics& g) {
    const auto r = getLocalBounds().toFloat();
    g.setColour(colour(h_ > 5 ? Token::app : Token::border)), g.fillRoundedRectangle(r, r.getHeight() / 2);
    g.setColour(colour(h_ > 5 ? Token::text : Token::muted)), g.fillRoundedRectangle(r.withWidth(r.getWidth() * float(std::clamp(v_, 0.0, 1.0))), r.getHeight() / 2);
}

// --- layout ---
namespace {
Piece* find(Group& g, const std::string& id) {
    for (auto& p : g.pieces) {
        if (p->id == id && p->it().getWantsKeyboardFocus()) return p.get();
        if (auto* in = dynamic_cast<Group*>(p.get())) if (auto* f = find(*in, id)) return f;
    }
    return nullptr;
}
}  // namespace
void Group::clear() {
    if (pieces.empty()) return;
    auto old = std::make_shared<std::vector<std::unique_ptr<Piece>>>(std::move(pieces));
    pieces.clear();
    for (auto& p : *old) removeChildComponent(&p->it());
    juce::MessageManager::callAsync([old] {});
}
void Group::refill(const std::function<void()>& f) {
    std::string had;
    if (auto* c = getCurrentlyFocusedComponent(); c && isParentOf(c)) if (auto* p = dynamic_cast<Piece*>(c)) had = p->id;
    clear(), f();
    if (getWidth() > 0) resized();  // its own size may stay the same
    if (!had.empty()) if (auto* p = find(*this, had)) p->it().grabKeyboardFocus();
}
void place(Piece& p, juce::Rectangle<int> to) {
    if (p.it().getBounds() != to) p.it().setBounds(to);
    else if (dynamic_cast<Group*>(&p)) p.it().resized();
}
int Row::wanted_width() {
    int w = 0, n = 0;
    for (const auto& p : pieces) if (p->it().isVisible()) w += p->wanted_width(), ++n;
    return w + gap_ * std::max(0, n - 1);
}
int Row::layout(int w, bool apply) {
    struct Item { Piece* p; int w, h; };
    std::vector<Item> line;
    int y = 0, used = 0;
    const auto flush = [&] {
        if (line.empty()) return;
        if (!wrap_ && used > w) line.back().w = std::max(24, line.back().w - used + w);  // the last one gives way
        int growing = 0, tall = 0;
        for (auto& i : line) growing += i.p->grow;
        for (auto& i : line) {
            if (growing && i.p->grow) i.w += std::max(0, w - used) / growing;
            i.h = i.p->height_for(i.w), tall = std::max(tall, i.h);
        }
        int x = 0;
        for (auto& i : line) {
            if (apply) place(*i.p, {x, y + (tall - i.h) / 2, i.w, i.h});
            x += i.w + gap_;
        }
        y += tall + std::min(gap_, 8), line.clear(), used = 0;
    };
    for (const auto& p : pieces) {
        if (!p->it().isVisible()) continue;
        const int pw = std::min(w, p->wanted_width());
        if (wrap_ && !line.empty() && used + gap_ + pw > w) flush();
        used += pw + (line.empty() ? 0 : gap_), line.push_back({p.get(), pw, 0});
    }
    flush();
    return std::max(0, y - std::min(gap_, 8));
}
int Column::wanted_width() {
    int w = 0;
    for (const auto& p : pieces) w = std::max(w, p->wanted_width());
    return std::min(max_width, w + pad_.getLeftAndRight());
}
int Column::height_for(int w) {
    w = std::min(w, max_width) - pad_.getLeftAndRight();
    int h = pad_.getTopAndBottom(), n = 0;
    for (const auto& p : pieces) if (p->it().isVisible()) h += p->height_for(w), ++n;
    return h + gap_ * std::max(0, n - 1);
}
void Column::resized() {
    const int w = std::min(getWidth(), max_width) - pad_.getLeftAndRight();
    int y = pad_.getTop();
    for (const auto& p : pieces) {
        if (!p->it().isVisible()) continue;
        const bool narrow = dynamic_cast<Button*>(p.get()) && !p->grow;  // a button is as wide as its text
        const int h = p->height_for(w);
        place(*p, {pad_.getLeft(), y, narrow ? std::min(w, p->wanted_width()) : w, h}), y += h + gap_;
    }
}
void Scroll::fit() {
    int w = getWidth();
    if (column.height_for(w) > getHeight()) w -= getScrollBarThickness();
    const juce::Rectangle<int> to(column.getX(), column.getY(), w, std::max(column.height_for(w), 1));
    if (column.getBounds() != to) column.setBounds(to);
    else column.resized();
}
void open_menu(const std::vector<Command>& entries) {
    juce::PopupMenu menu;
    for (const auto& c : entries) {
        if (c.label.empty()) { menu.addSeparator(); continue; }
        juce::PopupMenu::Item i(u8(c.label));
        i.itemID = -1, i.isEnabled = !c.off, i.shortcutKeyDescription = u8(c.keys), i.action = c.run;
        menu.addItem(std::move(i));
    }
    menu.showMenuAsync(juce::PopupMenu::Options().withMousePosition());
}
std::unique_ptr<Row> group(std::vector<std::unique_ptr<Button>> buttons) {
    auto r = std::make_unique<Row>(-1, false);
    for (std::size_t i = 0; i < buttons.size(); ++i) buttons[i]->side = i == 0 ? -1 : i + 1 == buttons.size() ? 1 : 2, r->add(std::move(buttons[i]));
    return r;
}
std::unique_ptr<Row> keyed(const std::string& s) {
    auto r = std::make_unique<Row>(4, true);
    for (auto rest = u8(s); rest.isNotEmpty(); rest = rest.trimStart()) {  // word by word, to break where a line ends
        const bool key = rest[0] == '[';
        const auto word = key ? rest.substring(1).upToFirstOccurrenceOf("]", false, false) : rest.upToFirstOccurrenceOf(" ", false, false);
        rest = rest.substring(word.length() + (key ? 2 : 0));
        if (key) r->make<Custom>(int(text_width(font(.92f), word)) + 10, [](int) { return 17; }, [word](juce::Graphics& g, juce::Rectangle<int> b) {
            g.setColour(colour(Token::border)), g.drawRoundedRectangle(b.toFloat().reduced(.5f), 3, 1), g.fillRect(b.withTrimmedTop(b.getHeight() - 2).reduced(2, 0));
            g.setColour(colour(Token::text)), g.setFont(font(.92f)), g.drawText(word, b, juce::Justification::centred, false);
        });
        else r->make<Text>(word.toStdString(), Token::muted);
    }
    return r;
}
std::unique_ptr<Row> labelled(const std::string& label, std::unique_ptr<Piece> p, int gap) {
    auto r = std::make_unique<Row>(gap, false);
    r->make<Text>(label, Token::muted), r->add(std::move(p));
    return r;
}

}  // namespace f0craft::desk
