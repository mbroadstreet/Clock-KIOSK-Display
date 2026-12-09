#pragma once

#include "Layout.h"
#include <pango/pangocairo.h>
#include <memory>

namespace clockdisplay {
struct MapUnref { void operator()(PangoFontMap* map) const { g_object_unref(map); } };
using FontMap = std::unique_ptr<PangoFontMap, MapUnref>;
FontMap prepare_fonts(const Config& cfg, Rect live);
}
