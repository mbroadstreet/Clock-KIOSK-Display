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
        const auto r = regions.front(), expected = solve_layout(viewport, c, false).time;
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
    CHECK(draw_frame(view, e) != fresh && solve_layout(viewport, c, e.state().compact).icons.w == 0);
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
    const auto expected = solve_layout(viewport, c, false).location;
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
                {"stale badge repaints only the affected weather column", badge_dirty_pixels},
                {"SDL dummy startup, keys and clean exit", dummy_sdl}});
}
