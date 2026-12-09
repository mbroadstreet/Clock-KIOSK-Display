#pragma once

#include "ClockWeatherEngine.h"
#include "Fonts.h"
#include <utility>

namespace clockdisplay {
class ClockView {
public:
    explicit ClockView(FontMap fonts);
    void replace_fonts(FontMap fonts) { fonts_ = std::move(fonts); }
    void render(cairo_t* cr, Rect viewport, const DisplayState& state, const Config& cfg) const;
private:
    FontMap fonts_;
};
// Single source of truth for Cairo clips and SDL upload offsets.
std::vector<Rect> dirty_rects(Rect viewport, const DisplayState& state, const Config& cfg, DirtyRegion dirty);
}
