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
enum class Vertical { Logical, Ink, InkBottom, Baseline };
struct Metrics { PangoRectangle ink{}, logical{}; int baseline = 0; };
class Text {
public:
    Text(cairo_t* cr, PangoFontMap* map, const std::string& family)
        : cr_(cr), context_(pango_font_map_create_context(map)), layout_(pango_layout_new(context_.get())),
          font_(pango_font_description_new(), pango_font_description_free) {
        pango_cairo_update_context(cr, context_.get());
        pango_font_description_set_family(font_.get(), family.c_str());
    }
    Metrics measure(std::string_view value, double size) {
        setup(value, size, false, -1, false, 1);
        return metrics();
    }
    void draw(Rect r, std::string_view value, double size, Color rgb, bool bold = false, bool center = true, int lines = 1,
              Vertical anchor = Vertical::Logical, int offset = 0) {
        if (!visible(cr_, r) || value.empty()) return;
        Clip leaf(cr_, r);
        const bool ink_aligned = anchor == Vertical::Ink || anchor == Vertical::InkBottom;
        setup(value, size, bold, r.w * PANGO_SCALE, center && !ink_aligned, lines);
        const auto m = metrics();
        int x = r.x, y = r.y + std::max(0, (r.h - m.logical.height) / 2);
        if (ink_aligned) {
            if (center) x += std::max(0, (r.w - m.ink.width) / 2) - m.ink.x;
            const int room = std::max(0, r.h - m.ink.height);
            const int top = anchor == Vertical::InkBottom ? room - offset : room / 2 + offset;
            y = r.y + std::clamp(top, 0, room) - m.ink.y;
        } else if (anchor == Vertical::Baseline) {
            y = offset - m.baseline;
        }
        tint(cr_, rgb);
        cairo_move_to(cr_, x, y);
        pango_cairo_show_layout(cr_, layout_.get());
    }
private:
    void setup(std::string_view value, double size, bool bold, int width, bool center, int lines) {
        pango_font_description_set_size(font_.get(), static_cast<int>(std::lround(size * PANGO_SCALE)));
        pango_font_description_set_weight(font_.get(), bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
        pango_layout_set_font_description(layout_.get(), font_.get());
        pango_layout_set_width(layout_.get(), width);
        pango_layout_set_height(layout_.get(), -lines);
        pango_layout_set_single_paragraph_mode(layout_.get(), lines == 1);
        pango_layout_set_wrap(layout_.get(), PANGO_WRAP_WORD_CHAR);
        pango_layout_set_ellipsize(layout_.get(), PANGO_ELLIPSIZE_END);
        pango_layout_set_alignment(layout_.get(), center ? PANGO_ALIGN_CENTER : PANGO_ALIGN_LEFT);
        // Paths in a reload diagnostic can contain non-UTF-8 bytes on Linux.
        std::unique_ptr<gchar, decltype(&g_free)> utf8(g_utf8_make_valid(value.data(), static_cast<gssize>(value.size())), g_free);
        pango_layout_set_text(layout_.get(), utf8.get(), -1);
    }
    Metrics metrics() const {
        Metrics m;
        pango_layout_get_pixel_extents(layout_.get(), &m.ink, &m.logical);
        m.baseline = PANGO_PIXELS(pango_layout_get_baseline(layout_.get()));
        return m;
    }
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
double current_scale(Rect a) { return std::clamp(a.h / 63.0, 0.2, 1.0); }
int scaled_px(double size, double scale) { return static_cast<int>(std::lround(size * scale)); }
void current_band(cairo_t* cr, Text& text, Rect a, const DisplayState& s, const Config& c, bool usable) {
    if (!visible(cr, a)) return;
    Clip band(cr, a);
    const auto& p = c.visual.palette;
    const double scale = current_scale(a), temp_size = 28 * scale, condition_size = 11 * scale;
    const auto temperature = usable ? temp(s.weather->temperature) + (s.weather->units == TemperatureUnit::Fahrenheit ? 'F' : 'C') : std::string(en::placeholder);
    const auto condition = usable ? wmo_to_label(s.weather->wmo) : en::unavailable;
    const auto tm = text.measure(temperature, temp_size), cm = text.measure(condition, condition_size);
    const int width = std::max({tm.logical.width, cm.logical.width, tm.ink.width, cm.ink.width});
    const auto group = solve_current_layout(a, s.compact, c.visual.show_moon_phase, width);
    if (group.weather.w) draw_weather_icon(cr, group.weather, usable ? wmo_to_icon_id(s.weather->wmo, s.weather->is_day) : "wi-na", c.visual);
    if (group.moon.w) draw_moon_icon(cr, group.moon, s.moon, c.visual);
    // Align visible ink rather than stacking font line boxes and their leading.
    const int gap = std::max(1, scaled_px(3, scale));
    const int second = std::min(a.h, cm.ink.height), first = std::min(a.h - second, tm.ink.height);
    const int fit_gap = std::min(gap, a.h - first - second);
    const int top = (a.h - first - fit_gap - second) / 2;
    text.draw(strip(group.text, top, first), temperature, temp_size, p.weather_text, false, true, 1, Vertical::Ink);
    text.draw(strip(group.text, top + first + fit_gap, second), condition, condition_size, p.weather_text, false, true, 1, Vertical::Ink);
}
void location_band(cairo_t* cr, Text& text, Rect b, double scale, const DisplayState& s, const Config& c) {
    if (!visible(cr, b)) return;
    Clip band(cr, b);
    const double pt = 11 * scale;
    std::string name;
    if (!c.location_label.empty()) {
        std::unique_ptr<gchar, decltype(&g_free)> label(g_utf8_strup(c.location_label.c_str(), -1), g_free);
        name = std::string(label.get()) + ' ';
    }
    name += en::weather;
    const bool degraded = s.freshness == Freshness::Stale || s.freshness == Freshness::Expired;
    const auto badge = degraded ? std::string("  \u00b7  ") + std::string(age_label(s.freshness)) : std::string{};
    const int badge_w = degraded ? std::min(b.w, text.measure(badge, pt).logical.width) : 0;
    const int name_w = std::min(b.w - badge_w, text.measure(name, pt).logical.width);
    const int x = b.x + (b.w - name_w - badge_w) / 2;
    // Raise the cap center to the midpoint between the reference 2A content
    // envelope (ending ~10 px above 2B) and the top edge of the forecast strip.
    const auto caps = text.measure(en::weather, pt);
    const int top = std::clamp((b.h - caps.ink.height) / 2 - scaled_px(5, scale), 0,
                               std::max(0, b.h - caps.ink.height));
    const int baseline = b.y + top - caps.ink.y + caps.baseline;
    text.draw({x, b.y, name_w, b.h}, name, pt, c.visual.palette.weather_text, false, true, 1, Vertical::Baseline, baseline);
    text.draw({x + name_w, b.y, badge_w, b.h}, badge, pt, c.visual.palette.weather_badge, false, true, 1, Vertical::Baseline, baseline);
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
        text.draw(strip(r, y, row), wday, c.visual.forecast_day_size_pt * scale, p.weather_text);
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
    const auto layout = solve_layout(v, cfg);
    Text text(cr, fonts_.get(), cfg.visual.font_family);
    const double scale = clock_font_scale(v);
    text.draw(layout.time, state.time, cfg.visual.time_size_pt * scale, cfg.visual.palette.time,
              true, true, 1, Vertical::InkBottom, scaled_px(4, scale));
    text.draw(layout.date, state.date, cfg.visual.date_size_pt * scale, cfg.visual.palette.date,
              true, true, 1, Vertical::Ink, scaled_px(2, scale));
    const bool usable = state.weather && state.freshness != Freshness::Expired && state.freshness != Freshness::Unavailable;
    current_band(cr, text, layout.band2a, state, cfg, usable);
    location_band(cr, text, layout.band2b, current_scale(layout.band2a), state, cfg);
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
    const auto l = solve_layout(v, cfg);
    if (has(dirty, DirtyRegion::TimeOnly)) result.push_back(l.time);
    if (has(dirty, DirtyRegion::Weather)) result.push_back({v.x, l.band2.y, v.w, l.band2.h + l.band3.h});
    else {
        if (has(dirty, DirtyRegion::Location)) result.push_back(l.band2b);
        if (has(dirty, DirtyRegion::Icons) && !state.compact && cfg.visual.show_moon_phase) result.push_back(l.band2a);
    }
    if (has(dirty, DirtyRegion::Overlay)) result.push_back(overlay_rect(v));
    if (has(dirty, DirtyRegion::Toast)) result.push_back(toast_rect(v));
    return result;
}
}
