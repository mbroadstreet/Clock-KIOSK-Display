#include "Test.h"
#include "Layout.h"

#include <array>
#include <numeric>

using namespace test;

namespace {
void reference() {
    const auto r = solve_layout({0, 0, 480, 320}, {}, false);
    CHECK(r.band1.h == 109 && r.band2.h == 89 && r.band3.h == 122);
    CHECK(r.time.y == 12 && r.time.h == 55 && r.date.y == 67 && r.date.h == 42);
    CHECK(r.location.x == 4 && r.location.w == 160 && r.icons.w == 151 && r.current.w == 161);
    CHECK(r.forecast.size() == 7 && r.forecast.front().x == 4);
    const std::array<int, 7> expected{{68, 68, 68, 67, 67, 67, 67}};
    for (unsigned i = 0; i < expected.size(); ++i) {
        CHECK(r.forecast[i].w == expected[i] && r.forecast[i].y == 198 && r.forecast[i].h == 112);
    }
    CHECK(r.forecast.back().x + r.forecast.back().w == 476);
}
void resized() {
    struct Expected { int w, h, b1, b2, b3, n; };
    for (auto e : {Expected{320, 240, 82, 67, 91, 5}, {800, 480, 164, 134, 182, 7},
                   {1280, 720, 245, 200, 275, 7}, {481, 321, 109, 89, 123, 7}}) {
        const auto l = solve_layout({23, 15, e.w, e.h}, {}, false);
        CHECK(l.band1.y == 15 && l.band1.h == e.b1 && l.band2.h == e.b2 && l.band3.h == e.b3);
        CHECK(l.band3.y + l.band3.h == 15 + e.h);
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
            const auto l = solve_layout({0, 0, width, 320}, c, false);
            const unsigned cap = width == 299 ? 3 : width == 360 ? 7 : 5;
            CHECK(l.forecast.size() == std::min(cap, static_cast<unsigned>(days)));
            CHECK(l.band1.h == 109 && l.band2.y == 109 && l.band2.h == 89);
        }
    }
}
void compact() {
    const auto l = solve_layout({0, 0, 480, 320}, {}, true);
    CHECK(l.icons.w == 0 && l.location.w == 236 && l.current.w == 236);
    CHECK(l.current.x == l.location.x + l.location.w && l.forecast.size() == 7);
}
}
int main() {
    return run({{"reference bands and remainder", reference}, {"four responsive viewports", resized},
                {"clamp thresholds and zero forecast", clamps}, {"compact has no gutter", compact}});
}
