#pragma once

#include "Config.h"
#include <vector>

namespace clockdisplay {
struct Rect { int x = 0, y = 0, w = 0, h = 0; };
struct Layout {
    Rect band1, band2, band2a, band2b, band3, time, date, location_repaint;
    std::vector<Rect> forecast;
};
struct CurrentLayout { Rect weather, text, moon; };
Layout solve_layout(Rect viewport, const Config& cfg);
CurrentLayout solve_current_layout(Rect band2b, bool compact, bool show_moon, int text_width);
int current_cluster_top(int band_height, int content_height);
double clock_font_scale(Rect viewport);
}
