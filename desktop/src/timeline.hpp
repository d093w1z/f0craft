// One timeline for every view of a song: where a time is on the screen and back, zoom, snap, following the
// playhead, and the ruler, grid and loop drawn over it. The geometry needs no window: the tests use it.
#pragma once

#include "schema/umds.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace juce { class Graphics; }

namespace f0craft::desk {

struct Timeline {
    double pps = 80;  // pixels a second
    int scroll_x = 0;
    int head = 0;                                    // the headers left of the time 0, when not scrolled
    const std::vector<umds::Beat>* beats = nullptr;  // where they were detected; else a grid of beat_len
    double beat_len = 0;                             // seconds; 0: no tempo, seconds instead
    int per_bar = 4;

    float X(double t) const { return float(head + t * pps - scroll_x); }
    double T(double px) const { return (px - head + scroll_x) / pps; }
    static double clamp_pps(double v) { return std::clamp(v, 1.0, 640.0); }
    bool has_beats() const { return beats && !beats->empty(); }

    // Zoomed by f with the time at px kept there; left of the headers, the middle of the view. The scroll is
    // not clamped: the owner knows how long its timeline is.
    void zoom(double f, double px, int view_w) {
        if (px < head) px = view_w / 2.0;
        const double t = T(px);
        pps = clamp_pps(pps * f), scroll_x = int(std::lround(t * pps - (px - head)));
    }
    // The furthest scroll for a timeline `end` seconds long in a view `view_w` wide.
    int most(double end, int view_w) const { return std::max(0, int(head + end * pps) - view_w); }
    // To a `div`th of a beat; with div 0 or free, to the millisecond.
    double snap(double t, int div, bool free = false) const {
        if (!div || free) return std::max(0.0, std::round(t * 1000) / 1000);
        if (beats && beats->size() > 1) {
            const auto& b = *beats;
            auto i = std::upper_bound(b.begin(), b.end(), t, [](double v, const umds::Beat& x) { return v < x.time_sec; }) - b.begin() - 1;
            i = std::clamp<std::ptrdiff_t>(i, 0, std::ptrdiff_t(b.size()) - 2);
            const double a = b[std::size_t(i)].time_sec, step = std::max(1e-3, (b[std::size_t(i) + 1].time_sec - a) / div);
            return std::max(0.0, a + std::round((t - a) / step) * step);
        }
        const double step = beat_len > 0 ? beat_len / div : .05;
        return std::max(0.0, std::round(t / step) * step);
    }
    // Following the playhead at t: where to scroll once it is about to leave the view.
    std::optional<double> follow(double t, int view_w) const {
        if (const float x = X(t); x > float(view_w) * .85f || x < float(head)) return t * pps - (view_w - head) * .15;
        return std::nullopt;
    }
};

// Bars and beats, bars brighter than beats, beats than their parts (shown once a beat is 48 pixels wide), and
// every other bar shaded to keep the place. From the headers to w.
void draw_grid(juce::Graphics& g, const Timeline& l, int w, float top, float bottom);
// The bar numbers (or seconds) along the top, `h` high.
void draw_ruler(juce::Graphics& g, const Timeline& l, int w, int h);
// The loop, `to` 0 for none: its brace on the ruler and its stretch across everything below `top`.
void draw_loop(juce::Graphics& g, const Timeline& l, double from, double to, float top, float h);

}  // namespace f0craft::desk
