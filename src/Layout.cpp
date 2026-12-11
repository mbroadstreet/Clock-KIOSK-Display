#include "Layout.h"

#include <algorithm>
#include <cmath>

namespace clockdisplay {
Layout solve_layout(Rect v, const Config& cfg) {
    Layout out;
    const int w = std::max(0, v.w), h = std::max(0, v.h);
    const int b1 = static_cast<int>(std::lround(h * (109.0 / 320))),
              b2 = std::min(h - b1, static_cast<int>(std::lround(h * (89.0 / 320))));
    out.band1 = {v.x, v.y, w, b1};
    out.band2 = {v.x, v.y + b1, w, b2};
    out.band3 = {v.x, v.y + b1 + b2, w, h - b1 - b2};
    const int top = std::min(b1, cfg.visual.margin_top_px);
    const int avail = b1 - top;
    const int time = static_cast<int>(std::lround(avail * (55.0 / 97)));
    // Expand the paint/upload envelope upwards without moving the date edge.
    const int lift = std::min(top, static_cast<int>(std::lround(5 * clock_font_scale(v))));
    out.time = {v.x, v.y + top - lift, w, time + lift};
    out.date = {v.x, v.y + top + time, w, avail - time};
    const int inset = std::min(4, w / 2), inner = w - 2 * inset, x = v.x + inset;
    const int a = static_cast<int>(std::lround(b2 * (26.0 / 89)));
    out.band2a = {x, out.band2.y, inner, a};
    out.band2b = {x, out.band2.y + a, inner, b2 - a};
    // Translate the header paint envelope upward, intersected with Band 2A.
    // Keep the full width to clear both the old and new inline badge layouts.
    const int header_lift = static_cast<int>(std::lround(a / 26.0));
    out.location_repaint = {x, out.band2a.y, inner, a - header_lift};
    const int cols = std::min(cfg.visual.forecast_days, w < 300 ? 3 : w < 360 ? 5 : 7);
    int col_x = x;
    for (int i = 0; i < cols; ++i) {
        const int col_w = inner / cols + (i < inner % cols ? 1 : 0);
        out.forecast.push_back({col_x, out.band3.y, col_w, std::max(0, out.band3.h - 10)});
        col_x += col_w;
    }
    return out;
}

int current_cluster_top(int band_height, int content_height) {
    const int slack = std::max(0, band_height - content_height);
    const int shift = static_cast<int>(std::lround(2.0 * band_height / 63));
    return std::clamp(slack / 2 + shift, 0, slack);
}

CurrentLayout solve_current_layout(Rect r, bool compact, bool show_moon, int text_width) {
    if (compact) return {{}, r, {}};
    const int n = show_moon ? 2 : 1;
    const double scale = std::clamp(r.h / 63.0, 0.0, 1.0);
    const int side = std::min(static_cast<int>(std::lround(40 * scale)), r.w / (n + 2));
    const int gap = side > 0 ? std::min(static_cast<int>(std::lround(6 * scale)), side / 2) : 0;
    const int w = std::clamp(text_width, 0, r.w - n * (side + gap));
    const int x = r.x + (r.w - w - n * (side + gap)) / 2;
    const int y = r.y + current_cluster_top(r.h, side);
    const Rect weather{x, y, side, side};
    const Rect text{x + side + gap, r.y, w, r.h};
    const Rect moon = show_moon ? Rect{text.x + text.w + gap, y, side, side} : Rect{};
    return {weather, text, moon};
}

double clock_font_scale(Rect v) { return std::clamp(v.h / 320.0, 0.1, 1.0); }
}
