#include "Test.h"
#include "Layout.h"

#include <array>
#include <numeric>

using namespace test;

namespace {
void reference() {
    const auto r = solve_layout({0, 0, 480, 320}, {});
    CHECK(r.band1.h == 109 && r.band2.h == 89 && r.band3.h == 122);
    CHECK(r.time.y == 12 && r.time.h == 55 && r.date.y == 67 && r.date.h == 42);
    CHECK(r.band2a.x == 4 && r.band2a.w == 472 && r.band2a.y == 109 && r.band2a.h == 26);
    CHECK(r.location_repaint.x == 4 && r.location_repaint.w == 472 && r.location_repaint.y == 109 && r.location_repaint.h == 25);
    CHECK(r.band2b.x == 4 && r.band2b.w == 472 && r.band2b.y == 135 && r.band2b.h == 63);
    CHECK(r.forecast.size() == 7 && r.forecast.front().x == 4);
    const std::array<int, 7> expected{{68, 68, 68, 67, 67, 67, 67}};
    for (unsigned i = 0; i < expected.size(); ++i) {
        CHECK(r.forecast[i].w == expected[i] && r.forecast[i].y == 198 && r.forecast[i].h == 112);
    }
    CHECK(r.forecast.back().x + r.forecast.back().w == 476);
}
void resized() {
    struct Expected { int w, h, b1, b2, b3, n, shift; };
    for (auto e : {Expected{320, 240, 82, 67, 91, 5, 1}, {800, 480, 164, 134, 182, 7, 3},
                   {1280, 720, 245, 200, 275, 7, 5}, {481, 321, 109, 89, 123, 7, 2}}) {
        const auto l = solve_layout({23, 15, e.w, e.h}, {});
        CHECK(l.band1.y == 15 && l.band1.h == e.b1 && l.band2.h == e.b2 && l.band3.h == e.b3);
        CHECK(l.band3.y + l.band3.h == 15 + e.h);
        CHECK(l.band2a.y == l.band2.y && l.band2a.y + l.band2a.h == l.band2b.y);
        CHECK(l.band2b.y + l.band2b.h == l.band3.y && l.band2a.w == e.w - 8 && l.band2b.w == l.band2a.w);
        CHECK(l.location_repaint.x == l.band2a.x && l.location_repaint.w == l.band2a.w && l.location_repaint.y == l.band2a.y);
        CHECK(l.band2a.h - l.location_repaint.h == (e.h < 480 ? 1 : 2));
        const auto group = solve_current_layout(l.band2b, false, true, 104);
        CHECK(group.weather.y - l.band2b.y == (l.band2b.h - group.weather.h) / 2 + e.shift);
        CHECK(group.weather.y == group.moon.y && group.weather.y + group.weather.h <= l.band3.y);
        CHECK(l.forecast.size() == static_cast<unsigned>(e.n));
        int x = 27;
        for (const auto& r : l.forecast) {
            CHECK(r.x == x && r.h == e.b3 - 10);
            x += r.w;
        }
        CHECK(x == 23 + e.w - 4);
    }
}
void clamps() {
    for (auto width : {299, 300, 359, 360}) {
        for (auto days : {0, 3, 5, 7}) {
            Config c; c.visual.forecast_days = days;
            const auto l = solve_layout({0, 0, width, 320}, c);
            const unsigned cap = width == 299 ? 3 : width == 360 ? 7 : 5;
            CHECK(l.forecast.size() == std::min(cap, static_cast<unsigned>(days)));
            CHECK(l.band1.h == 109 && l.band2.y == 109 && l.band2.h == 89);
        }
    }
}
void compact() {
    const auto l = solve_layout({0, 0, 480, 320}, {});
    const auto g = solve_current_layout(l.band2b, true, true, 105);
    CHECK(g.weather.w == 0 && g.moon.w == 0 && g.text.x == 4 && g.text.w == 472 && l.forecast.size() == 7);
}
void current_group() {
    const auto a = solve_layout({0, 0, 480, 320}, {}).band2b;
    const auto g = solve_current_layout(a, false, true, 104);
    CHECK(g.weather.w == 40 && g.weather.h == 40 && g.moon.w == 40 && g.moon.h == 40 && g.weather.y == g.moon.y);
    CHECK(g.weather.y == 148);
    CHECK(current_cluster_top(63, 45) == 11 && current_cluster_top(31, 26) == 3);
    CHECK(current_cluster_top(4, 4) == 0 && current_cluster_top(4, 3) == 0);
    CHECK(g.text.x - (g.weather.x + g.weather.w) == 6 && g.moon.x - (g.text.x + g.text.w) == 6);
    CHECK(g.text.x * 2 + g.text.w == 480 && g.weather.x + g.moon.x + g.moon.w == 480);
    const auto moonless = solve_current_layout(a, false, false, 104);
    CHECK(moonless.moon.w == 0 && moonless.weather.x + moonless.text.x + moonless.text.w == 480);
    const auto narrow = solve_layout({7, 5, 240, 160}, {}).band2b;
    const auto clamped = solve_current_layout(narrow, false, true, 1000);
    CHECK(clamped.weather.x == narrow.x && clamped.moon.x + clamped.moon.w == narrow.x + narrow.w);
}
}
int main() {
    return run({{"reference bands and remainder", reference}, {"four responsive viewports", resized},
                {"clamp thresholds and zero forecast", clamps}, {"compact has no gutter", compact},
                {"centered icon group and moonless reflow", current_group}});
}
