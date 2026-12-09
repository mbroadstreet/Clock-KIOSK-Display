#include "Layout.h"

#include <algorithm>
#include <cmath>

namespace clockdisplay {
Layout solve_layout(Rect v, const Config& cfg, bool compact) {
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
    out.time = {v.x, v.y + top, w, time};
    out.date = {v.x, v.y + top + time, w, avail - time};
    const int inset = std::min(4, w / 2), inner = w - 2 * inset, x = v.x + inset;
    const bool text_only = compact || !cfg.visual.show_icons;
    const int left = text_only ? inner / 2 : static_cast<int>(std::lround(inner * 0.34));
    const int middle = text_only ? 0 : static_cast<int>(std::lround(inner * 0.32));
    out.location = {x, out.band2.y, left, b2};
    out.icons = {x + left, out.band2.y, middle, b2};
    out.current = {x + left + middle, out.band2.y, inner - left - middle, b2};
    const int cols = std::min(cfg.visual.forecast_days, w < 300 ? 3 : w < 360 ? 5 : 7);
    int col_x = x;
    for (int i = 0; i < cols; ++i) {
        const int col_w = inner / cols + (i < inner % cols ? 1 : 0);
        out.forecast.push_back({col_x, out.band3.y, col_w, std::max(0, out.band3.h - 10)});
        col_x += col_w;
    }
    return out;
}

double clock_font_scale(Rect v) { return std::clamp(v.h / 320.0, 0.1, 1.0); }
}
