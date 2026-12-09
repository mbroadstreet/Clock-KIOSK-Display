#pragma once

#include "Layout.h"
#include <cairo.h>
#include <string_view>

namespace clockdisplay {
std::string_view wmo_to_icon_id(int code, bool is_day);
std::string_view wmo_to_label(int code);
void draw_weather_icon(cairo_t* cr, Rect bounds, std::string_view id, const Visual& visual);
void draw_moon_icon(cairo_t* cr, Rect bounds, int slot, const Visual& visual);
}
