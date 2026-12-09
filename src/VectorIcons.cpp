#include "VectorIcons.h"
#include "BakedWeatherIcons.h"
#include "Strings.h"

#include <algorithm>
#include <iterator>

namespace clockdisplay {
namespace {
constexpr bool glyph_ids_sorted() {
    for (std::size_t i = 1; i < std::size(baked::glyphs); ++i)
        if (!(baked::glyphs[i - 1].id < baked::glyphs[i].id)) return false;
    return true;
}
static_assert(glyph_ids_sorted(), "baked IDs must be strictly sorted for lookup");
void tint(cairo_t* cr, Color rgb) { cairo_set_source_rgb(cr, rgb.r, rgb.g, rgb.b); }
const baked::Glyph& glyph(std::string_view id) {
    const auto lookup = [](std::string_view name) {
        return std::lower_bound(std::begin(baked::glyphs), std::end(baked::glyphs), name,
                                [](const baked::Glyph& g, std::string_view key) { return g.id < key; });
    };
    const auto it = lookup(id);
    return it != std::end(baked::glyphs) && it->id == id ? *it : *lookup("wi-na");
}
void fill(cairo_t* cr, const baked::Glyph& g, std::size_t first, std::size_t end, Color rgb) {
    cairo_new_path(cr);
    for (auto i = first; i < end; ++i) {
        const auto& op = g.ops[i];
        const auto& p = op.p;
        switch (op.op) {
        case baked::Op::Move: cairo_move_to(cr, p[0], p[1]); break;
        case baked::Op::Line: cairo_line_to(cr, p[0], p[1]); break;
        case baked::Op::Cubic: cairo_curve_to(cr, p[0], p[1], p[2], p[3], p[4], p[5]); break;
        case baked::Op::Close: cairo_close_path(cr); break;
        }
    }
    tint(cr, rgb);
    cairo_fill(cr);
}
void draw(cairo_t* cr, Rect r, const baked::Glyph& g, Color base, const Visual& v) {
    if (r.w <= 0 || r.h <= 0) return;
    const double side = std::min(r.w, r.h);
    cairo_save(cr);
    cairo_rectangle(cr, r.x, r.y, r.w, r.h);
    cairo_clip(cr);
    cairo_translate(cr, r.x + (r.w - side) / 2, r.y + (r.h - side) / 2);
    cairo_scale(cr, side / 30, side / 30);
    cairo_set_fill_rule(cr, g.even_odd ? CAIRO_FILL_RULE_EVEN_ODD : CAIRO_FILL_RULE_WINDING);
    if (v.twotone && g.cloud_end) {
        fill(cr, g, 0, g.cloud_end, v.palette.icon_cloud);
        fill(cr, g, g.cloud_end, g.size, g.accent == baked::Accent::Snow ? v.palette.icon_snow : v.palette.icon_rain);
    } else fill(cr, g, 0, g.size, base);
    cairo_restore(cr);
}
Color semantic(std::string_view id, const Palette& p) {
    const auto contains = [id](std::string_view part) { return id.find(part) != std::string_view::npos; };
    if (id == "wi-na") return p.weather_text;
    if (id == "wi-day-sunny") return p.icon_sun;
    if (id == "wi-night-clear" || contains("moon-")) return p.icon_moon;
    if (contains("snow") || contains("sleet")) return p.icon_snow;
    if (contains("rain") || contains("showers") || contains("sprinkle") || contains("thunderstorm")) return p.icon_rain;
    return p.icon_cloud;
}
}
std::string_view wmo_to_icon_id(int code, bool day) {
    switch (code) {
    case 0: case 1: return day ? "wi-day-sunny" : "wi-night-clear";
    case 2: return day ? "wi-day-cloudy" : "wi-night-partly-cloudy";
    case 3: return "wi-cloudy";
    case 45: return day ? "wi-day-fog" : "wi-night-fog";
    case 48: return "wi-fog";
    case 51: case 53: case 55: return "wi-sprinkle";
    case 56: case 57: return day ? "wi-day-rain-mix" : "wi-night-rain-mix";
    case 61: case 63: case 65: return "wi-rain";
    case 66: case 67: return "wi-sleet";
    case 71: case 73: case 75: case 77: return "wi-snow";
    case 80: case 81: case 82: return "wi-showers";
    case 85: case 86: return day ? "wi-day-snow" : "wi-night-snow";
    case 95: case 96: case 99: return day ? "wi-day-thunderstorm" : "wi-night-thunderstorm";
    default: return "wi-na";
    }
}
std::string_view wmo_to_label(int code) { return en::condition(code); }
void draw_weather_icon(cairo_t* cr, Rect r, std::string_view id, const Visual& visual) {
    const auto& g = glyph(id);
    draw(cr, r, g, semantic(g.id, visual.palette), visual);
}
void draw_moon_icon(cairo_t* cr, Rect r, int slot, const Visual& visual) {
    if (slot < 0 || slot >= 28) return;
    const auto index = (visual.alt_moon ? baked::moon_alt : baked::moon_outline)[slot];
    draw(cr, r, baked::glyphs[index], visual.palette.icon_moon, visual);
}
}
