#include "Fonts.h"
#include "Strings.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace clockdisplay {
namespace {
struct Unref { void operator()(gpointer p) const { g_object_unref(p); } };
using Desc = std::unique_ptr<PangoFontDescription, decltype(&pango_font_description_free)>;
Desc description(const Config& c, PangoWeight weight) {
    Desc d(pango_font_description_new(), pango_font_description_free);
    pango_font_description_set_family(d.get(), c.visual.font_family.c_str());
    pango_font_description_set_weight(d.get(), weight);
    pango_font_description_set_size(d.get(), 13 * PANGO_SCALE);
    return d;
}
void validate_extents(PangoContext* context, const Config& c, Rect v) {
    const auto regions = solve_layout(v, c);
    std::unique_ptr<PangoLayout, Unref> text(pango_layout_new(context));
    auto d = description(c, PANGO_WEIGHT_BOLD);
    for (bool time : {true, false}) {
        const auto rect = time ? regions.time : regions.date;
        const int pt = time ? c.visual.time_size_pt : c.visual.date_size_pt;
        pango_font_description_set_size(d.get(), static_cast<int>(std::lround(pt * clock_font_scale(v) * PANGO_SCALE)));
        pango_layout_set_font_description(text.get(), d.get());
        // Check all displayed hour/meridiem formats and the widest numeric fields.
        for (int hour = 0; hour < (time ? 24 : 1); ++hour) {
            for (int sample = 0; sample < 10; ++sample) {
                std::tm t{};
                t.tm_hour = hour; t.tm_min = (sample * 11) % 60; t.tm_sec = t.tm_min;
                t.tm_mon = (sample + 2) % 12; t.tm_mday = (sample * 11) % 31 + 1; t.tm_year = 100 + sample * 11;
                const auto label = time ? en::time(t, c.visual) : en::date(t, c.visual);
                pango_layout_set_text(text.get(), label.c_str(), -1);
                PangoRectangle ink{}, logical{};
                pango_layout_get_pixel_extents(text.get(), &ink, &logical);
                // Clock/date painting positions the actual ink, so line-box
                // leading need not fit vertically inside the fixed dirty rect.
                if (logical.width > rect.w || ink.width > rect.w || ink.height > rect.h || rect.h <= 0)
                    throw std::runtime_error("unusable " + std::string(time ? "time" : "date") + " font extents in viewport " +
                                             std::to_string(v.w) + 'x' + std::to_string(v.h));
            }
        }
    }
}
}
FontMap prepare_fonts(const Config& cfg, Rect live) {
    FontMap map(pango_cairo_font_map_new());
    pango_cairo_font_map_set_resolution(PANGO_CAIRO_FONT_MAP(map.get()), 96.0);
    PangoFontFamily** families = nullptr;
    int count = 0;
    pango_font_map_list_families(map.get(), &families, &count);
    std::unique_ptr<PangoFontFamily*, decltype(&g_free)> list(families, g_free);
    bool exact = false;
    for (int i = 0; i < count; ++i) {
        if (cfg.visual.font_family == pango_font_family_get_name(families[i])) exact = true;
    }
    if (!exact) throw std::runtime_error("font family not found: " + cfg.visual.font_family);
    std::unique_ptr<PangoContext, Unref> context(pango_font_map_create_context(map.get()));
    for (auto weight : {PANGO_WEIGHT_NORMAL, PANGO_WEIGHT_BOLD}) {
        const auto d = description(cfg, weight);
        std::unique_ptr<PangoFont, Unref> font(pango_font_map_load_font(map.get(), context.get(), d.get()));
        if (!font) throw std::runtime_error("cannot load configured font: " + cfg.visual.font_family);
        Desc actual(pango_font_describe(font.get()), pango_font_description_free);
        const char* family = pango_font_description_get_family(actual.get());
        if (!family || cfg.visual.font_family != family || pango_font_description_get_style(actual.get()) != PANGO_STYLE_NORMAL ||
            pango_font_description_get_weight(actual.get()) != weight)
            throw std::runtime_error("font family/normal/bold face substitution: " + cfg.visual.font_family);
    }
    validate_extents(context.get(), cfg, {0, 0, cfg.width, cfg.height});
    if (live.w != cfg.width || live.h != cfg.height) validate_extents(context.get(), cfg, live);
    return map;
}
}
