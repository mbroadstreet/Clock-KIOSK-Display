#include "Test.h"
#include "Strings.h"
#include <cmath>

using namespace test;

namespace {
void boundaries() {
    FakeClock t;
    t.advance(microseconds(250200));
    ClockWeatherEngine e(t, {});
    CHECK(e.next_wakeup_ms() == 750 && e.take_dirty() == DirtyRegion::Full);
    t.advance(microseconds(749500));
    e.tick();
    CHECK(e.next_wakeup_ms() == 1 && e.take_dirty() == DirtyRegion::None);
    t.advance(microseconds(300));
    CHECK(e.next_wakeup_ms() == 1); // sampled boundary already passed before wait
    e.tick();
    CHECK(e.next_wakeup_ms() == 1000 && e.take_dirty() == DirtyRegion::TimeOnly);
    Config cfg; cfg.visual.show_seconds = false;
    ClockWeatherEngine minutes(t, cfg);
    CHECK(minutes.next_wakeup_ms() == 9000);
    minutes.take_dirty();
    t.advance(seconds(1)); minutes.tick();
    CHECK(minutes.next_wakeup_ms() == 8000 && minutes.take_dirty() == DirtyRegion::None);
    t.advance(seconds(8)); minutes.tick();
    CHECK(minutes.state().time == "4:16 AM" && minutes.next_wakeup_ms() == 60000);
    CHECK(minutes.take_dirty() == DirtyRegion::TimeOnly);
}
void wall_jumps() {
    FakeClock t;
    ClockWeatherEngine e(t, {});
    e.take_dirty();
    t.wall += seconds(29) + milliseconds(900); t.mono += seconds(1);
    CHECK(e.next_wakeup_ms() == 1);
    e.tick();
    CHECK(e.take_dirty() == DirtyRegion::Full && e.next_wakeup_ms() == 100);
    t.wall -= minutes(10); t.mono += seconds(1); e.tick();
    CHECK(e.take_dirty() == DirtyRegion::Full);
    t.offset = 3600; t.advance(seconds(1)); e.tick();
    CHECK(e.take_dirty() == DirtyRegion::Full && e.state().time == "5:06:20 AM");
}
void date_and_actions() {
    FakeClock t;
    t.wall = utc(2026, 12, 31, 23, 59, 59);
    ClockWeatherEngine e(t, {});
    e.take_dirty();
    t.advance(seconds(1)); e.tick();
    CHECK(e.state().date == "1/1/2027" && e.take_dirty() == DirtyRegion::Full);
    e.toggle_compact();
    CHECK(e.state().compact && e.take_dirty() == DirtyRegion::Full);
    e.toggle_overlay();
    CHECK(e.state().overlay && e.take_dirty() == DirtyRegion::Full);
    e.invalidate(); CHECK(e.take_dirty() == DirtyRegion::Full);
}
void cooldown_and_toast() {
    FakeClock t;
    Config cfg; cfg.weather_file = "unused.json"; cfg.visual.show_seconds = false;
    ClockWeatherEngine e(t, cfg);
    e.take_dirty();
    CHECK(e.request_weather());
    CHECK(e.state().toast == en::refreshing && e.next_wakeup_ms() == 4000);
    CHECK(!e.request_weather() && e.state().toast == en::cooldown);
    CHECK(e.take_dirty() == DirtyRegion::Toast);
    t.advance(seconds(4)); e.tick();
    CHECK(e.state().toast.empty() && e.take_dirty() == DirtyRegion::Toast);
    t.wall += hours(8); t.mono += seconds(55); e.tick();
    CHECK(!e.request_weather());
    t.wall -= hours(9); t.mono += seconds(1); e.tick();
    CHECK(e.request_weather());
}
void lunar_slots() {
    const auto epoch = utc(2000, 1, 6, 18, 14);
    const double period = 29.53058867 * 86400;
    CHECK(lunar_slot(epoch) == 0);
    for (int i = -56; i <= 56; ++i) {
        const auto shifted = epoch + seconds(static_cast<long long>(std::llround(period * i / 28)));
        CHECK(lunar_slot(shifted) == (i % 28 + 28) % 28);
    }
    CHECK(lunar_slot(epoch + seconds(static_cast<long long>(period * 27.49 / 28))) == 27);
    CHECK(lunar_slot(epoch + seconds(static_cast<long long>(period * 27.51 / 28))) == 0);
}
void freshness_and_generation() {
    FakeClock t;
    Config cfg; cfg.visual.show_seconds = false;
    ClockWeatherEngine e(t, cfg);
    CHECK(e.state().freshness == Freshness::Unavailable);
    auto weather = std::make_shared<WeatherSnapshot>();
    weather->fetched_mono = t.mono; weather->fetched_wall = t.wall;
    e.weather_result(e.generation(), weather);
    CHECK(e.state().freshness == Freshness::Fresh && e.take_dirty() == DirtyRegion::Full);
    t.advance(seconds(cfg.stale_seconds) - milliseconds(200)); e.tick();
    CHECK(e.state().freshness == Freshness::Fresh && e.next_wakeup_ms() == 200);
    e.take_dirty();
    t.advance(milliseconds(200)); e.tick();
    const auto stale = e.take_dirty();
    CHECK(e.state().freshness == Freshness::Stale && has(stale, DirtyRegion::Location) && !has(stale, DirtyRegion::Weather));
    t.advance(seconds(cfg.expire_seconds - cfg.stale_seconds)); e.tick();
    CHECK(e.state().freshness == Freshness::Expired);
    t.wall -= days_since_epoch({1970, 1, 2}) * hours(24); t.mono += seconds(1); e.tick();
    CHECK(e.state().freshness == Freshness::Expired && e.state().weather == weather);
    e.weather_result(e.generation(), {});
    CHECK(e.state().weather == weather);
    const auto old = e.generation();
    CHECK(e.reload([&] { return ReloadCandidate{cfg, {}}; }));
    e.weather_result(old, weather);
    CHECK(!e.state().weather && e.state().freshness == Freshness::Unavailable);
}
}
int main() {
    return run({{"positive sub-ms and second/minute alignment", boundaries}, {"forward/backward and local offset changes", wall_jumps},
                {"date rollover and full invalidations", date_and_actions}, {"manual cooldown and bounded toast expiry", cooldown_and_toast},
                {"lunar epoch and wrap", lunar_slots}, {"monotonic freshness and rejected old generation", freshness_and_generation}});
}
