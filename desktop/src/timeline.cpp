#include "timeline.hpp"

#include "theme.hpp"

#include <string>

namespace f0craft::desk {

void draw_grid(juce::Graphics& g, const Timeline& l, int width, float top, float bottom) {
    const double t0 = l.T(l.head), t1 = l.T(width);
    std::vector<std::pair<double, bool>> times;
    int bar = 0;
    if (l.has_beats()) {
        for (const auto& b : *l.beats) {
            if (b.time_sec < t0 - 4) { bar += b.is_downbeat; continue; }
            if (b.time_sec > t1 + 4) break;
            times.emplace_back(b.time_sec, b.is_downbeat);
        }
    } else {
        const double step = l.beat_len > 0 ? l.beat_len : 1;
        const int first = std::max(0, int(std::floor(t0 / step)));
        bar = l.beat_len > 0 ? (first + l.per_bar - 1) / l.per_bar : first;
        for (int i = first; i * step <= t1 + step; ++i) times.emplace_back(i * step, l.beat_len > 0 ? i % l.per_bar == 0 : true);
    }
    const auto x = [&](double t) { return std::round(l.X(t)); };
    const float w = float(width), h = bottom - top, head = float(l.head);
    for (std::size_t i = 0; i < times.size(); ++i) {
        const auto [t, down] = times[i];
        if (down && ++bar % 2 == 0) {
            double to = t1;
            for (std::size_t k = i + 1; k < times.size(); ++k) if (times[k].second) { to = times[k].first; break; }
            const float from = std::max(head, x(t));
            if (x(to) > from) g.setColour(colour(Token::grid_shade)), g.fillRect(from, top, x(to) - from, h);
        }
        if (i + 1 < times.size() && (times[i + 1].first - t) * l.pps >= 48) {
            g.setColour(colour(Token::grid_sub));
            for (int k = 1; k < 4; ++k) if (const float at = x(t + (times[i + 1].first - t) * k / 4); at >= head && at <= w) g.fillRect(at, top, 1.0f, h);
        }
        if (const float at = x(t); at >= head && at <= w) g.setColour(colour(down ? Token::grid_bar : Token::grid_beat)), g.fillRect(at, top, 1.0f, h);
    }
}

void draw_ruler(juce::Graphics& g, const Timeline& l, int w, int h) {
    const double t0 = l.T(l.head), t1 = l.T(w);
    g.setColour(colour(Token::raised)), g.fillRect(l.head, 0, w - l.head, h);
    const auto muted = colour(Token::muted);
    g.setFont(font());
    const auto tick = [&](double t, const std::string& s, bool big) {
        const float x = std::round(l.X(t));
        if (x < float(l.head) - 40 || x > float(w)) return;
        g.setColour(muted), g.fillRect(x, big ? 10.0f : 18.0f, 1.0f, big ? float(h) - 10 : float(h) - 18);
        if (!s.empty()) g.drawText(u8(s), juce::Rectangle<float>(x + 4, 1, 1000, 20), juce::Justification::centredLeft, false);
    };
    const int every = l.pps < 12 ? 8 : l.pps < 30 ? 4 : l.pps < 60 ? 2 : 1;
    if (l.has_beats()) {
        int bar = 0;
        for (const auto& b : *l.beats) {
            bar += b.is_downbeat;
            if (b.time_sec > t1) break;
            if (b.time_sec >= t0 - 2 && (b.is_downbeat || l.pps >= 12)) tick(b.time_sec, b.is_downbeat && (bar - 1) % every == 0 ? std::to_string(bar) : "", b.is_downbeat);
        }
        return;
    }
    const double step = l.beat_len > 0 ? l.beat_len : 1;
    const int n = l.per_bar;
    for (int i = std::max(0, int(std::floor(t0 / step)) - 4); i * step <= t1; ++i) {
        const bool big = l.beat_len <= 0 || i % n == 0;
        tick(i * step, l.beat_len > 0 ? (i % (n * every) == 0 ? std::to_string(i / n + 1) : "") : (i % every == 0 ? std::to_string(i) + "s" : ""), big);
    }
}

void draw_loop(juce::Graphics& g, const Timeline& l, double from_sec, double to_sec, float top, float h) {
    const float from = l.X(from_sec);
    if (to_sec > 0) {
        const float to = l.X(to_sec);
        g.setColour(colour(Token::loop)), g.fillRect(from, top, to - from, h - top);
        g.setColour(colour(Token::select).withAlpha(.85f)), g.fillRect(from, 2.0f, to - from, 7.0f);
        g.setColour(colour(Token::select)), g.fillRect(to - 1, 0.0f, 2.0f, h);
    }
    juce::Path p;
    p.addTriangle(from - 6, 0, from + 6, 0, from, 8);
    g.setColour(colour(Token::select)), g.fillRect(from - 1, 0.0f, 2.0f, h), g.fillPath(p);
}

}  // namespace f0craft::desk
