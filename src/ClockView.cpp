#include "ClockView.h"
#include "Strings.h"
#include "VectorIcons.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>
#include <utility>

namespace clockdisplay {
namespace {
struct Clip {
    cairo_t* cr;
    Clip(cairo_t* c, Rect r) : cr(c) { cairo_save(cr); cairo_rectangle(cr, r.x, r.y, r.w, r.h); cairo_clip(cr); }
    ~Clip() { cairo_restore(cr); }
    Clip(const Clip&) = delete;
    Clip& operator=(const Clip&) = delete;
};
void tint(cairo_t* cr, Color rgb) { cairo_set_source_rgb(cr, rgb.r, rgb.g, rgb.b); }
bool visible(cairo_t* cr, Rect r) {
    double l, t, b, d;
    cairo_clip_extents(cr, &l, &t, &b, &d);
    return r.w > 0 && r.h > 0 && r.x < b && r.x + r.w > l && r.y < d && r.y + r.h > t;
}
Rect strip(Rect r, int y, int h) { return {r.x, r.y + y, r.w, h}; }
Rect inset(Rect r, int x, int y) { return {r.x + x, r.y + y, std::max(0, r.w - x * 2), std::max(0, r.h - y * 2)}; }
Rect toast_rect(Rect r) { return {r.x, r.y + r.h - std::min(26, r.h), r.w, std::min(26, r.h)}; }
Rect overlay_rect(Rect r) { return inset(r, std::min(8, r.w / 2), std::min(12, r.h / 2)); }
struct Unref { void operator()(gpointer p) const { g_object_unref(p); } };
class Text {
public:
    Text(cairo_t* cr, PangoFontMap* map, const std::string& family)
        : cr_(cr), context_(pango_font_map_create_context(map)), layout_(pango_layout_new(context_.get())),
          font_(pango_font_description_new(), pango_font_description_free) {
        pango_cairo_update_context(cr, context_.get());
        pango_font_description_set_family(font_.get(), family.c_str());
    }
    void draw(Rect r, std::string_view value, double size, Color rgb, bool bold = false, bool center = true, int lines = 1) {
        if (!visible(cr_, r) || value.empty()) return;
        Clip leaf(cr_, r);
        pango_font_description_set_size(font_.get(), static_cast<int>(std::lround(size * PANGO_SCALE)));
        pango_font_description_set_weight(font_.get(), bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
        pango_layout_set_font_description(layout_.get(), font_.get());
        pango_layout_set_width(layout_.get(), r.w * PANGO_SCALE);
        pango_layout_set_height(layout_.get(), -lines);
        pango_layout_set_single_paragraph_mode(layout_.get(), lines == 1);
        pango_layout_set_wrap(layout_.get(), PANGO_WRAP_WORD_CHAR);
        pango_layout_set_ellipsize(layout_.get(), PANGO_ELLIPSIZE_END);
        pango_layout_set_alignment(layout_.get(), center ? PANGO_ALIGN_CENTER : PANGO_ALIGN_LEFT);
        // Paths in a reload diagnostic can contain non-UTF-8 bytes on Linux.
        std::unique_ptr<gchar, decltype(&g_free)> utf8(g_utf8_make_valid(value.data(), static_cast<gssize>(value.size())), g_free);
        pango_layout_set_text(layout_.get(), utf8.get(), -1);
        int h = 0;
        pango_layout_get_pixel_size(layout_.get(), nullptr, &h);
        tint(cr_, rgb);
        cairo_move_to(cr_, r.x, r.y + std::max(0, (r.h - h) / 2));
        pango_cairo_show_layout(cr_, layout_.get());
    }
private:
    cairo_t* cr_;
    std::unique_ptr<PangoContext, Unref> context_;
    std::unique_ptr<PangoLayout, Unref> layout_;
    std::unique_ptr<PangoFontDescription, decltype(&pango_font_description_free)> font_;
};
std::string temp(double value) { return std::to_string(std::lround(value)) + "\u00b0"; }
std::string_view age_label(Freshness freshness) {
    switch (freshness) {
    case Freshness::Fresh: return en::fresh;
    case Freshness::Stale: return en::stale;
    case Freshness::Expired: return en::expired;
    case Freshness::Unavailable: return en::missing;
    }
    return en::missing;
}
std::string coords(const DisplayState& s, const Config& c) {
    if (!s.weather && (!c.latitude || !c.longitude)) return std::string(en::placeholder);
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(4) << (s.weather ? s.weather->latitude : *c.latitude) << ", "
      << (s.weather ? s.weather->longitude : *c.longitude);
    if (s.weather) o << " / " << s.weather->zone;
    return o.str();
}
void current_band(cairo_t* cr, Text& text, const Layout& layout, const DisplayState& s, const Config& c, bool usable) {
    if (!visible(cr, layout.band2)) return;
    Clip band(cr, layout.band2);
    const auto& p = c.visual.palette;
    const bool badge = s.freshness == Freshness::Stale || s.freshness == Freshness::Expired;
    const auto left = inset(layout.location, 2, 0);
    const auto right = inset(layout.current, 2, 0);
    const double scale = std::clamp(layout.band2.h / 89.0, 0.2, 1.0);
    const int row = std::max(1, static_cast<int>(std::lround(21 * scale)));
    const int badge_h = std::max(1, static_cast<int>(std::lround(17 * scale)));
    const int top = std::max(0, (left.h - row * (c.location_label.empty() ? 1 : 2) - (badge ? badge_h : 0)) / 2);
    int row_y = top;
    if (!c.location_label.empty()) {
        std::unique_ptr<gchar, decltype(&g_free)> label(g_utf8_strup(c.location_label.c_str(), -1), g_free);
        text.draw(strip(left, row_y, row), label.get(), 13 * scale, p.weather_text, true);
        row_y += row;
    }
    text.draw(strip(left, row_y, row), en::weather, 13 * scale, p.weather_text);
    if (badge) text.draw(strip(left, row_y + row, badge_h), age_label(s.freshness), 10 * scale, p.weather_badge, true);
    if (!s.compact) {
        const auto r = layout.icons;
        Clip cell(cr, r);
        const int primary = std::max(1, static_cast<int>(std::lround(44 * scale)));
        const bool show_moon = c.visual.show_moon_phase;
        const int moon = show_moon ? std::max(1, static_cast<int>(std::lround(24 * scale))) : 0;
        const int icon_top = std::max(0, (r.h - primary - moon) / 2);
        draw_weather_icon(cr, strip(r, icon_top, primary), usable ? wmo_to_icon_id(s.weather->wmo, s.weather->is_day) : "wi-na", c.visual);
        if (show_moon) draw_moon_icon(cr, strip(r, icon_top + primary, moon), s.moon, c.visual);
    }
    const int temp_h = std::max(1, static_cast<int>(std::lround(45 * scale)));
    const int condition_h = std::max(1, static_cast<int>(std::lround(19 * scale)));
    const int right_top = std::max(0, (right.h - temp_h - condition_h) / 2);
    const auto temperature = usable ? temp(s.weather->temperature) + (s.weather->units == TemperatureUnit::Fahrenheit ? 'F' : 'C') : std::string(en::placeholder);
    text.draw(strip(right, right_top, temp_h), temperature, 28 * scale, p.weather_text);
    text.draw(strip(right, right_top + temp_h, condition_h), usable ? wmo_to_label(s.weather->wmo) : en::unavailable, 11 * scale, p.weather_text);
}
void forecast_band(cairo_t* cr, Text& text, const Layout& layout, const DisplayState& s, const Config& c, bool usable) {
    const auto& p = c.visual.palette;
    for (std::size_t i = 0; i < layout.forecast.size(); ++i) {
        const auto r = layout.forecast[i];
        if (!visible(cr, r)) continue;
        Clip column(cr, r);
        if (i % 2 == 0) {
            cairo_set_source_rgba(cr, 50.0 / 255, 50.0 / 255, 50.0 / 255, 0.12);
            cairo_paint(cr);
        }
        const auto* day = usable && i < s.weather->daily.size() ? &s.weather->daily[i] : nullptr;
        const auto wday = day ? en::weekday(weekday_from_iso(day->iso_date)) : en::placeholder;
        const double scale = std::clamp(r.h / 112.0, 0.18, 1.0);
        const int row = std::max(1, static_cast<int>(std::lround(21 * scale)));
        const int icon_h = s.compact ? 0 : std::max(1, static_cast<int>(std::lround(24 * scale)));
        int y = std::max(0, (r.h - row * 3 - icon_h) / 2);
        text.draw(strip(r, y, row), wday, 12 * scale, p.weather_text, true);
        y += row;
        if (icon_h) draw_weather_icon(cr, strip(r, y, icon_h), day ? wmo_to_icon_id(day->wmo, true) : "wi-na", c.visual);
        y += icon_h;
        text.draw(strip(r, y, row), day ? temp(day->high) : std::string(en::placeholder), 12 * scale, p.forecast_high);
        text.draw(strip(r, y + row, row), day ? temp(day->low) : std::string(en::placeholder), 12 * scale, p.forecast_low);
    }
}
void overlay(cairo_t* cr, Text& text, Rect r, const DisplayState& s, const Config& c) {
    if (!visible(cr, r)) return;
    Clip panel(cr, r);
    cairo_set_source_rgba(cr, 0.075, 0.087, 0.106, 0.95);
    cairo_paint(cr);
    constexpr Color bright{0xe0e4ea}, muted{0xb0bcc8};
    const Rect body = inset(r, 10, 5);
    const double scale = std::clamp(r.h / 260.0, 0.4, 1.0);
    const int row = std::max(1, static_cast<int>(std::lround(22 * scale)));
    int y = 0;
    const auto entry = [&](std::string_view label, std::string_view value) {
        text.draw(strip(body, y, row), std::string(label) + std::string(value), 11 * scale, muted, false, false);
        y += row;
    };
    text.draw(strip(body, y, row), en::help_title, 14 * scale, bright, true, false);
    y += row;
    text.draw(strip(body, y, row * 2), en::help_keys, 11 * scale, bright, false, false, 2);
    y += row * 2;
    entry(en::preset_label, c.preset.empty() ? en::placeholder : std::string_view(c.preset));
    entry(en::provider_label, c.provider);
    auto freshness = std::string(age_label(s.freshness));
    if (s.weather) freshness += " / " + std::to_string(std::chrono::duration_cast<std::chrono::minutes>(s.age).count()) + " min";
    entry(en::freshness_label, freshness);
    entry(en::coords_label, coords(s, c));
    entry(en::reload_label, s.reload_status);
    if (s.weather && s.weather->open_meteo_attribution) entry({}, en::credit);
}
}
ClockView::ClockView(FontMap fonts) : fonts_(std::move(fonts)) {}
void ClockView::render(cairo_t* cr, Rect v, const DisplayState& state, const Config& cfg) const {
    Clip frame(cr, v);
    cairo_save(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    tint(cr, cfg.visual.palette.background);
    cairo_paint(cr);
    cairo_restore(cr);
    const auto layout = solve_layout(v, cfg, state.compact);
    Text text(cr, fonts_.get(), cfg.visual.font_family);
    const double scale = clock_font_scale(v);
    text.draw(layout.time, state.time, cfg.visual.time_size_pt * scale, cfg.visual.palette.time, true);
    text.draw(layout.date, state.date, cfg.visual.date_size_pt * scale, cfg.visual.palette.date, true);
    const bool usable = state.weather && state.freshness != Freshness::Expired && state.freshness != Freshness::Unavailable;
    current_band(cr, text, layout, state, cfg, usable);
    forecast_band(cr, text, layout, state, cfg, usable);
    if (state.overlay) overlay(cr, text, overlay_rect(v), state, cfg);
    const auto toast = toast_rect(v);
    if (!state.toast.empty() && visible(cr, toast)) {
        Clip row(cr, toast);
        cairo_set_source_rgba(cr, 0.11, 0.12, 0.15, 0.96);
        cairo_paint(cr);
        text.draw(inset(toast, 5, 0), state.toast, 10, Color{0xe0e4ea});
    }
}
std::vector<Rect> dirty_rects(Rect v, const DisplayState& state, const Config& cfg, DirtyRegion dirty) {
    if (dirty == DirtyRegion::Full) return {v};
    std::vector<Rect> result;
    const auto l = solve_layout(v, cfg, state.compact);
    if (has(dirty, DirtyRegion::TimeOnly)) result.push_back(l.time);
    if (has(dirty, DirtyRegion::Weather)) result.push_back({v.x, l.band2.y, v.w, l.band2.h + l.band3.h});
    else {
        if (has(dirty, DirtyRegion::Location)) result.push_back(l.location);
        if (has(dirty, DirtyRegion::Icons)) result.push_back(l.icons);
    }
    if (has(dirty, DirtyRegion::Overlay)) result.push_back(overlay_rect(v));
    if (has(dirty, DirtyRegion::Toast)) result.push_back(toast_rect(v));
    return result;
}
}
