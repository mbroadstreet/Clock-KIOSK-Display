#pragma once

#include "Config.h"
#include <vector>

namespace clockdisplay {
struct Rect { int x = 0, y = 0, w = 0, h = 0; };
struct Layout {
    Rect band1, band2, band3, time, date, location, icons, current;
    std::vector<Rect> forecast;
};
Layout solve_layout(Rect viewport, const Config& cfg, bool compact_mode);
double clock_font_scale(Rect viewport);
}
