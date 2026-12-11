#include "Test.h"
#include "ClockView.h"
#include "SdlShell.h"
#include "VectorIcons.h"

#include <SDL.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <queue>

using namespace test;

namespace {
constexpr Rect viewport{0, 0, 480, 320};
std::filesystem::path fixture;
class Image {
public:
    explicit Image(int w = viewport.w, int h = viewport.h)
        : w(w), h(h), surface(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h), cairo_surface_destroy),
          cr(cairo_create(surface.get()), cairo_destroy) { CHECK(cairo_status(cr.get()) == CAIRO_STATUS_SUCCESS); }
    std::vector<std::uint32_t> pixels() const {
        cairo_surface_flush(surface.get());
        const auto* data = cairo_image_surface_get_data(surface.get());
        const int stride = cairo_image_surface_get_stride(surface.get());
        std::vector<std::uint32_t> out(static_cast<unsigned>(w * h));
        for (int y = 0; y < h; ++y) std::memcpy(out.data() + y * w, data + y * stride, w * sizeof(out[0]));
        return out;
    }
    int w, h;
    std::unique_ptr<cairo_surface_t, decltype(&cairo_surface_destroy)> surface;
    std::unique_ptr<cairo_t, decltype(&cairo_destroy)> cr;
};
std::vector<std::uint32_t> icon(std::string_view id, bool twotone) {
    Image img(120, 120);
    Visual v; v.twotone = twotone;
    draw_weather_icon(img.cr.get(), {0, 0, 120, 120}, id, v);
    return img.pixels();
}
std::size_t painted(const std::vector<std::uint32_t>& px) {
    return std::count_if(px.begin(), px.end(), [](auto p) { return (p >> 24) != 0; });
}
bool encloses_transparent_hole(const std::vector<std::uint32_t>& p) {
    constexpr int w = 120, h = 120;
    std::vector<bool> seen(p.size());
    std::queue<int> pending;
    auto queue = [&](int x, int y) {
        const int i = y * w + x;
        if (x >= 0 && x < w && y >= 0 && y < h && !seen[i] && p[i] == 0) { seen[i] = true; pending.push(i); }
    };
    for (int x = 0; x < w; ++x) { queue(x, 0); queue(x, h - 1); }
    for (int y = 0; y < h; ++y) { queue(0, y); queue(w - 1, y); }
    while (!pending.empty()) {
        const int i = pending.front(), x = i % w, y = i / w;
        pending.pop();
        queue(x - 1, y); queue(x + 1, y); queue(x, y - 1); queue(x, y + 1);
    }
    for (unsigned i = 0; i < p.size(); ++i) if (!seen[i] && p[i] == 0) return true;
    return false;
}
void weather_glyphs() {
    for (int code : {0, 1, 2, 3, 45, 48, 51, 53, 55, 56, 57, 61, 63, 65, 66, 67, 71, 73, 75, 77, 80, 81, 82, 85, 86, 95, 96, 99}) {
        CHECK(wmo_to_label(code) != "unavailable");
        for (bool day : {false, true}) {
            const auto id = wmo_to_icon_id(code, day);
            CHECK(id != "wi-na" && icon(id, true) != icon("wi-na", true) && painted(icon(id, true)) > 100);
        }
    }
    CHECK(wmo_to_label(1111) == "unavailable" && wmo_to_icon_id(1111, true) == "wi-na");
    CHECK(wmo_to_label(2) == "scattered clouds" && wmo_to_icon_id(2, false) == "wi-night-partly-cloudy");
    CHECK(wmo_to_icon_id(2, false) != wmo_to_icon_id(2, true));
}
void tone_and_fill() {
    for (std::string_view id : {"wi-rain", "wi-showers", "wi-sprinkle", "wi-snow", "wi-sleet"}) {
        const auto single = icon(id, false), two = icon(id, true);
        const auto accent = (id == "wi-snow" || id == "wi-sleet") ? 0xffb7b6b7u : 0xff446478u;
        CHECK(std::count(two.begin(), two.end(), 0xff828282u) > 30);
        CHECK(std::count(two.begin(), two.end(), accent) > 30);
        CHECK(std::count(single.begin(), single.end(), 0xff828282u) == 0);
        unsigned mask_delta = 0;
        for (unsigned i = 0; i < single.size(); ++i) {
            const int a = static_cast<int>(single[i] >> 24), b = static_cast<int>(two[i] >> 24);
            mask_delta += static_cast<unsigned>(std::abs(a - b));
        }
        CHECK(mask_delta < 255 * 12); // bounded AA variation; no colored fill holes or removed lobes
    }
    for (auto id : {"wi-thunderstorm", "wi-day-cloudy", "wi-night-partly-cloudy", "wi-day-rain"}) CHECK(icon(id, true) == icon(id, false));
    CHECK(encloses_transparent_hole(icon("wi-day-cloudy", true)));
    CHECK(encloses_transparent_hole(icon("wi-night-partly-cloudy", true)));
}
void moons() {
    const auto frame = [](int slot, bool alt) {
        Image img(120, 120);
        Visual v; v.alt_moon = alt;
        draw_moon_icon(img.cr.get(), {0, 0, 120, 120}, slot, v);
        return img.pixels();
    };
    for (int slot = 0; slot < 28; ++slot) for (bool alt : {false, true}) CHECK(painted(frame(slot, alt)) > 100);
    CHECK(frame(5, false) == frame(6, false) && frame(5, true) != frame(6, true));
    CHECK(frame(9, false) != frame(9, true));
    CHECK(painted(frame(-1, false)) == 0 && painted(frame(28, true)) == 0);
}
Snapshot snapshot(FakeClock& t) { return FileWeatherProvider(fixture, TemperatureUnit::Fahrenheit).load_at(t.wall, t.mono); }
std::vector<std::uint32_t> draw_frame(const ClockView& view, const ClockWeatherEngine& e) {
    Image image; view.render(image.cr.get(), viewport, e.state(), e.config()); return image.pixels();
}
void dirty_time_pixels() {
    const Config c;
    const ClockView view(prepare_fonts(c, viewport));
    for (bool overlay : {false, true}) {
        FakeClock t;
        ClockWeatherEngine e(t, c, snapshot(t));
        if (overlay) e.toggle_overlay();
        Image partial;
        view.render(partial.cr.get(), viewport, e.state(), e.config());
        e.take_dirty();
        const auto before = partial.pixels();
        t.advance(seconds(1)); e.tick();
        const auto dirty = e.take_dirty();
        CHECK(dirty == DirtyRegion::TimeOnly);
        const auto regions = dirty_rects(viewport, e.state(), e.config(), dirty);
        CHECK(regions.size() == 1);
        const auto r = regions.front(), expected = solve_layout(viewport, c).time;
        CHECK(r.x == expected.x && r.y == expected.y && r.w == expected.w && r.h == expected.h);
        cairo_rectangle(partial.cr.get(), r.x, r.y, r.w, r.h);
        cairo_clip(partial.cr.get());
        view.render(partial.cr.get(), viewport, e.state(), e.config());
        const auto after = partial.pixels();
        CHECK(after == draw_frame(view, e) && after != before);
        for (int y = 0; y < viewport.h; ++y) if (y < r.y || y >= r.y + r.h)
            CHECK(std::equal(before.begin() + y * viewport.w, before.begin() + (y + 1) * viewport.w, after.begin() + y * viewport.w));
    }
}
void modes_and_freshness() {
    FakeClock t;
    Config c;
    const ClockView view(prepare_fonts(c, viewport));
    auto attributed = std::make_shared<WeatherSnapshot>(*snapshot(t));
    attributed->open_meteo_attribution = true;
    ClockWeatherEngine e(t, c, attributed);
    const auto fresh = draw_frame(view, e);
    e.toggle_compact();
    CHECK(draw_frame(view, e) != fresh && e.state().compact);
    e.toggle_compact(); e.toggle_overlay();
    const auto credited = draw_frame(view, e);
    CHECK(credited != fresh);
    e.weather_result(e.generation(), snapshot(t));
    CHECK(draw_frame(view, e) != credited); // only the attribution flag differs
    e.toggle_overlay();
    t.advance(seconds(c.stale_seconds)); e.tick();
    const auto stale = draw_frame(view, e);
    CHECK(e.state().freshness == Freshness::Stale && stale != fresh);
    t.advance(seconds(c.expire_seconds - c.stale_seconds)); e.tick();
    const auto expired = draw_frame(view, e);
    CHECK(e.state().freshness == Freshness::Expired && expired != stale);
    ClockWeatherEngine none(t, c);
    CHECK(none.state().freshness == Freshness::Unavailable && draw_frame(view, none) != expired);
}
void badge_dirty_pixels() {
    FakeClock t;
    Config c;
    const ClockView view(prepare_fonts(c, viewport));
    ClockWeatherEngine e(t, c, snapshot(t));
    e.take_dirty();
    t.advance(seconds(c.stale_seconds) - milliseconds(1));
    e.tick(); e.take_dirty();
    Image partial;
    view.render(partial.cr.get(), viewport, e.state(), e.config());
    t.advance(milliseconds(1)); e.tick();
    const auto dirty = e.take_dirty();
    const auto rects = dirty_rects(viewport, e.state(), e.config(), dirty);
    const auto expected = solve_layout(viewport, c).location_repaint;
    CHECK(expected.x == 4 && expected.y == 109 && expected.w == 472 && expected.h == 25);
    CHECK(rects.size() == 2 && has(dirty, DirtyRegion::TimeOnly) && has(dirty, DirtyRegion::Location));
    CHECK(rects.back().x == expected.x && rects.back().y == expected.y && rects.back().w == expected.w && rects.back().h == expected.h);
    for (const auto r : rects) {
        cairo_save(partial.cr.get());
        cairo_rectangle(partial.cr.get(), r.x, r.y, r.w, r.h);
        cairo_clip(partial.cr.get());
        view.render(partial.cr.get(), viewport, e.state(), e.config());
        cairo_restore(partial.cr.get());
    }
    CHECK(partial.pixels() == draw_frame(view, e));
    auto stale = e.state();
    auto fresh = stale;
    fresh.freshness = Freshness::Fresh;
    Image a, b;
    view.render(a.cr.get(), viewport, fresh, c);
    view.render(b.cr.get(), viewport, stale, c);
    const auto pa = a.pixels(), pb = b.pixels();
    CHECK(pa != pb);
    for (int y = 0; y < viewport.h; ++y) for (int x = 0; x < viewport.w; ++x) {
        const bool in_band2b = y >= expected.y && y < expected.y + expected.h && x >= expected.x && x < expected.x + expected.w;
        if (!in_band2b) CHECK(pa[y * viewport.w + x] == pb[y * viewport.w + x]);
    }
}
Rect drawn_ink(const std::vector<std::uint32_t>& px, int stride, Rect r) {
    int left = r.x + r.w, right = r.x, top = r.y + r.h, bottom = r.y;
    for (int y = r.y; y < r.y + r.h; ++y) for (int x = r.x; x < r.x + r.w; ++x) {
        if ((px[y * stride + x] & 255u) < 16) continue;
        left = std::min(left, x); right = std::max(right, x + 1);
        top = std::min(top, y); bottom = std::max(bottom, y + 1);
    }
    return {left, top, std::max(0, right - left), std::max(0, bottom - top)};
}
Rect reference_ink(const char* label, const char* font, int* diagnostic_gap = nullptr) {
    Image image(480, 62);
    auto* layout = pango_cairo_create_layout(image.cr.get());
    auto* desc = pango_font_description_from_string(font);
    pango_cairo_context_set_resolution(pango_layout_get_context(layout), 96);
    pango_layout_set_font_description(layout, desc);
    pango_layout_set_text(layout, label, -1);
    if (diagnostic_gap) {
        auto* attrs = pango_attr_list_new();
        auto* digits = pango_attr_size_new(385 * PANGO_SCALE / 10);
        digits->end_index = 8;
        pango_attr_list_insert(attrs, digits);
        pango_layout_set_attributes(layout, attrs);
        pango_attr_list_unref(attrs);
        PangoRectangle space{};
        pango_layout_index_to_pos(layout, 8, &space);
        *diagnostic_gap = PANGO_PIXELS(space.x + space.width / 2);
    }
    cairo_set_source_rgb(image.cr.get(), 0.46, 0.46, 0.46);
    pango_cairo_show_layout(image.cr.get(), layout);
    pango_font_description_free(desc);
    g_object_unref(layout);
    const auto pixels = image.pixels();
    if (diagnostic_gap) {
        const int x = *diagnostic_gap;
        const auto left = drawn_ink(pixels, image.w, {0, 0, x, image.h});
        const auto right = drawn_ink(pixels, image.w, {x, 0, image.w - x, image.h});
        *diagnostic_gap = right.x - (left.x + left.w);
    }
    return drawn_ink(pixels, image.w, {0, 0, image.w, image.h});
}
void typography() {
    FakeClock t;
    t.wall = utc(2026, 12, 29, 12, 59, 59);
    const Config c;
    const ClockView view(prepare_fonts(c, viewport));
    ClockWeatherEngine e(t, c, snapshot(t));
    CHECK(e.state().time == "12:59:59 PM" && e.state().date == "12/29/2026");
    const auto l = solve_layout(viewport, c);
    const auto normal = draw_frame(view, e);
    const auto time = drawn_ink(normal, viewport.w, l.time), date = drawn_ink(normal, viewport.w, l.date);
    const auto want_date = reference_ink("12/29/2026", "Liberation Sans Bold 24");
    const auto want_suffix = reference_ink("PM", "Liberation Sans Bold 31.5");
    const auto legacy_suffix = reference_ink("PM", "Liberation Sans Bold 35");
    const auto want_digits = reference_ink("12:59:59", "Liberation Sans Bold 38.5");
    const int split = time.x + time.w - want_suffix.w - 3; // Inside the separator's empty ink columns.
    const auto digits = drawn_ink(normal, viewport.w, {0, l.time.y, split, l.time.h});
    const auto suffix = drawn_ink(normal, viewport.w, {split, l.time.y, viewport.w - split, l.time.h});
    CHECK(digits.h == want_digits.h && digits.h >= 36 && digits.h <= 38);
    CHECK(std::abs(digits.w - want_digits.w) <= 1 && suffix.h == want_suffix.h && suffix.h < legacy_suffix.h);
    CHECK(std::abs(suffix.w - want_suffix.w) <= 1 && suffix.h >= 28 && suffix.h <= 29);
    const int gap = suffix.x - (digits.x + digits.w);
    int diagnostic_gap = 0;
    reference_ink("12:59:59 PM", "Liberation Sans Bold 35", &diagnostic_gap);
    CHECK(std::abs(diagnostic_gap - gap - 3) <= 1);
    CHECK(std::abs(date.w - want_date.w) <= 2 && std::abs(date.h - want_date.h) <= 1);
    CHECK(date.y - (time.y + time.h) > 0 && date.y - (time.y + time.h) < 20);
    const auto first = l.forecast.front();
    const auto day = drawn_ink(normal, viewport.w, {first.x, first.y + 12, first.w, 21});
    const auto want_day = reference_ink("Wed", "Liberation Sans 10");
    CHECK(day.w > 0 && std::abs(day.w - want_day.w) <= 1 && std::abs(day.h - want_day.h) <= 1);

    e.toggle_compact();
    const auto compact = draw_frame(view, e);
    CHECK(std::equal(normal.begin(), normal.begin() + l.date.y * viewport.w, compact.begin()));
    for (const Rect v : {viewport, Rect{0, 0, 320, 240}, Rect{0, 0, 800, 480},
                         Rect{0, 0, 1280, 720}, Rect{0, 0, 481, 321}}) {
        for (const char* label : {"12:59:59 PM", "23:59:59"}) {
            auto state = e.state();
            state.time = label;
            const auto row = solve_layout(v, c).time;
            Image frame(v.w, v.h);
            view.render(frame.cr.get(), v, state, c);
            const auto ink = drawn_ink(frame.pixels(), v.w, row);
            CHECK(ink.w > 0 && ink.h > 0 && ink.x > row.x && ink.x + ink.w < row.x + row.w);
            CHECK(ink.y > row.y && ink.y + ink.h < row.y + row.h);
            CHECK(std::abs(ink.x * 2 + ink.w - v.w) <= 3);
        }
    }
    const auto a = drawn_ink(compact, viewport.w, l.band2b), b = drawn_ink(compact, viewport.w, l.band2a);
    CHECK(a.h > 0 && std::abs(2 * a.x + a.w - 480) <= 2);
    CHECK(b.h > 0 && std::abs(2 * b.x + b.w - 480) <= 3);
    CHECK(b.y >= l.band2a.y && b.y + b.h < a.y && a.y + a.h < l.band3.y);
    // A 40 px icon box is not 40 px of SVG ink: verify that both flank
    // regions are painted in standard mode and clear in compact mode.
    const Rect left{l.band2b.x, a.y, a.x - l.band2b.x, a.h};
    const Rect right{a.x + a.w, a.y, l.band2b.x + l.band2b.w - a.x - a.w, a.h};
    for (const auto side : {left, right}) {
        CHECK(drawn_ink(normal, viewport.w, side).w > 0);
        CHECK(drawn_ink(compact, viewport.w, side).w == 0);
    }
    const auto wanted_temp = reference_ink("37\u00b0F", "Liberation Sans 26");
    const auto wanted_condition = reference_ink("scattered clouds", "Liberation Sans 12");
    const int centered_top = l.band2b.y + (l.band2b.h - wanted_temp.h - 5 - wanted_condition.h) / 2;
    CHECK(std::abs(a.y - centered_top - 2) <= 1);
    const auto first_line = drawn_ink(compact, viewport.w, {a.x, a.y, a.w, wanted_temp.h + 1});
    const int next_y = a.y + wanted_temp.h + 1;
    const auto second_line = drawn_ink(compact, viewport.w, {a.x, next_y, a.w, a.y + a.h - next_y});
    CHECK(std::abs(first_line.w - wanted_temp.w) <= 1 && std::abs(first_line.h - wanted_temp.h) <= 1);
    CHECK(std::abs(second_line.w - wanted_condition.w) <= 1 && std::abs(second_line.h - wanted_condition.h) <= 1);
    CHECK(std::abs(second_line.y - first_line.y - first_line.h - 7) <= 1);
    const auto wanted_location = reference_ink("SPOKANE WEATHER", "Liberation Sans 11");
    CHECK(std::abs(b.w - wanted_location.w) <= 1 && std::abs(b.h - wanted_location.h) <= 1);

    for (const auto code : {2, 57}) {
        auto weather = std::make_shared<WeatherSnapshot>(*snapshot(t));
        weather->wmo = code;
        const auto want = reference_ink(code == 2 ? "scattered clouds" : "freezing drizzle", "Liberation Sans 12");
        ClockWeatherEngine example(t, c, weather);
        for (const bool is_compact : {false, true}) {
            if (is_compact) example.toggle_compact();
            const auto frame = draw_frame(view, example);
            // Both icon boxes are 40 px with a 6 px separation from the
            // centered text. The reference ink must fit inside this central
            // strip in either mode, with the visible 7 px gap intact.
            const int top = l.band2b.y + (l.band2b.h - wanted_temp.h - 7 - want.h) / 2 + 2;
            const int x = viewport.w / 2 - want.w / 2 - 3;
            const auto line = drawn_ink(frame, viewport.w, {x, top + wanted_temp.h + 6, want.w + 6, want.h + 3});
            CHECK(std::abs(line.w - want.w) <= 1 && std::abs(line.h - want.h) <= 1);
            CHECK(std::abs(2 * line.x + line.w - viewport.w) <= 3);
            CHECK(std::abs(line.y - (top + wanted_temp.h + 7)) <= 1);
        }
    }
}
bool has_ink_color(const std::vector<std::uint32_t>& pixels, Rect box, unsigned rgb) {
    for (int y = box.y; y < box.y + box.h; ++y) for (int x = box.x; x < box.x + box.w; ++x) {
        const auto p = pixels[y * viewport.w + x];
        const auto near = [&](unsigned shift) {
            return std::abs(int((p >> shift) & 255) - int((rgb >> shift) & 255)) <= 1;
        };
        if (near(0) && near(8) && near(16)) return true;
    }
    return false;
}
std::vector<std::uint32_t> reference_temperature(Rect box, const char* value, unsigned rgb, unsigned suffix, bool zebra) {
    Image img(box.w, box.h);
    const double bg = zebra ? 50.0 * 0.12 / 255 : 0;
    cairo_set_source_rgb(img.cr.get(), bg, bg, bg);
    cairo_paint(img.cr.get());
    auto* layout = pango_cairo_create_layout(img.cr.get());
    pango_cairo_context_set_resolution(pango_layout_get_context(layout), 96);
    auto* desc = pango_font_description_from_string("Liberation Sans 12");
    pango_layout_set_font_description(layout, desc);
    pango_font_description_free(desc);
    pango_layout_set_text(layout, value, -1);
    pango_layout_set_width(layout, box.w * PANGO_SCALE);
    pango_layout_set_alignment(layout, PANGO_ALIGN_CENTER);
    auto* list = pango_attr_list_new();
    auto* attr = pango_attr_foreground_new((suffix >> 16) * 257, ((suffix >> 8) & 255) * 257, (suffix & 255) * 257);
    attr->start_index = static_cast<guint>(std::strlen(value) - 1);
    attr->end_index = attr->start_index + 1;
    pango_attr_list_insert(list, attr);
    pango_layout_set_attributes(layout, list);
    pango_attr_list_unref(list);
    int height = 0;
    pango_layout_get_pixel_size(layout, nullptr, &height);
    cairo_set_source_rgb(img.cr.get(), (rgb >> 16) / 255.0, ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0);
    cairo_move_to(img.cr.get(), 0, (box.h - height) / 2);
    pango_cairo_show_layout(img.cr.get(), layout);
    g_object_unref(layout);
    return img.pixels();
}
void forecast_units() {
    FakeClock t;
    for (bool metric : {false, true}) {
        Config c;
        c.temperature_unit = metric ? TemperatureUnit::Celsius : TemperatureUnit::Fahrenheit;
        auto s = std::make_shared<WeatherSnapshot>(*snapshot(t));
        s->units = c.temperature_unit;
        for (auto& day : s->daily) { day.high = 105; day.low = -12; }
        for (bool custom : {false, true}) {
            const unsigned high = custom ? 0x4c9b2a : 0x806f6e, low = custom ? 0x592dbd : 0x717682;
            const unsigned high_unit = custom ? 0x3b7f1e : 0x6f514f, low_unit = custom ? 0x46209b : 0x515b71;
            c.visual.palette.forecast_high = Color{high}; c.visual.palette.forecast_low = Color{low};
            const ClockView view(prepare_fonts(c, viewport));
            const ClockWeatherEngine engine(t, c, s);
            const auto px = draw_frame(view, engine);
            const auto l = solve_layout(viewport, c);
            CHECK(has_ink_color(px, l.date, 0x464c5c));
            CHECK(has_ink_color(px, l.band2a, 0x464c56));
            CHECK(has_ink_color(px, l.band2b, 0x757475));
            const auto hi = reference_ink(metric ? "105\u00b0C" : "105\u00b0F", "Liberation Sans 12");
            const auto lo = reference_ink(metric ? "-12\u00b0C" : "-12\u00b0F", "Liberation Sans 12");
            for (std::size_t i = 0; i < l.forecast.size(); ++i) {
                const auto col = l.forecast[i];
                const Rect high_row{col.x, col.y + 57, col.w, 21}, low_row{col.x, col.y + 78, col.w, 21};
                for (bool is_high : {true, false}) {
                    const auto box = is_high ? high_row : low_row, expected = is_high ? hi : lo;
                    const auto ink = drawn_ink(px, viewport.w, box);
                    CHECK(std::abs(ink.w - expected.w) <= 2 && std::abs(ink.h - expected.h) <= 1);
                    CHECK(ink.x > box.x && ink.x + ink.w < box.x + box.w);
                    const auto label = is_high ? (metric ? "105\u00b0C" : "105\u00b0F") : (metric ? "-12\u00b0C" : "-12\u00b0F");
                    const auto ref = reference_temperature(box, label, is_high ? high : low, is_high ? high_unit : low_unit, i % 2 == 0);
                    for (int y = 0; y < box.h; ++y) for (int x = 0; x < box.w; ++x) {
                        const auto actual = px[(box.y + y) * viewport.w + box.x + x], wanted = ref[y * box.w + x];
                        for (const unsigned shift : {0, 8, 16})
                            CHECK(std::abs(int((actual >> shift) & 255) - int((wanted >> shift) & 255)) <= 2);
                    }
                }
            }
        }
    }
}
void dummy_sdl() {
    FakeClock t;
    const auto presets = load_config({std::nullopt, std::nullopt, false});
    auto cfg = presets.select(presets.initial);
    ClockWeatherEngine e(t, cfg);
    ClockView view(prepare_fonts(cfg, viewport));
    bool first_frame = false;
    const auto inject = [&](SDL_Keycode key) {
        SDL_Event k{}; k.type = SDL_KEYDOWN; k.key.keysym.sym = key;
        CHECK(SDL_PushEvent(&k) == 1);
    };
    const auto rc = run_sdl({}, presets, e, view, {}, [&] {
        CHECK(std::string_view(SDL_GetCurrentVideoDriver()) == "dummy");
        CHECK(SDL_ShowCursor(SDL_QUERY) == SDL_DISABLE && !SDL_IsScreenSaverEnabled());
        first_frame = true;
        inject(SDLK_F1); inject(SDLK_i); inject(SDLK_ESCAPE);
    });
    CHECK(rc == 0 && first_frame && e.state().overlay && e.state().compact && !SDL_WasInit(SDL_INIT_VIDEO));
}
}
int main(int argc, char** argv) {
    if (argc != 2) return 2;
    fixture = argv[1];
    return run({{"all WMO families and day/night choices", weather_glyphs}, {"audited tone boundaries and interior holes", tone_and_fill},
                {"28 plus 28 lunar slots and upstream quirk", moons}, {"time-only pixel parity including F1 overlay", dirty_time_pixels},
                {"compact, overlay attribution and freshness states", modes_and_freshness},
                {"font sizes, widest labels and inverted header spacing", typography},
                {"inline stale badge only repaints Band 2A", badge_dirty_pixels},
                {"F/C suffix fit and HSL colors in all seven columns", forecast_units},
                {"SDL dummy startup, keys and clean exit", dummy_sdl}});
}
