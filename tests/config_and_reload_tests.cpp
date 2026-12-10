#include "Test.h"
#include "Fonts.h"
#include "Strings.h"
#include "WeatherProvider.h"

using namespace test;

namespace {
ConfigSet parse(Workspace& w, std::string_view ini, std::optional<std::string> cli = {}) {
    return load_config({w.write("input.conf", ini), cli, std::nullopt});
}
void defaults() {
    const auto config = load_config({});
    const auto c = config.select(config.initial);
    CHECK(c.width == 480 && c.height == 320 && c.fullscreen);
    CHECK(c.visual.font_family == "Liberation Sans" && c.visual.time_size_pt == 35 && c.visual.date_size_pt == 24);
    CHECK(c.visual.forecast_day_size_pt == 10);
    CHECK(c.visual.weather_temp_size_pt == 26 && c.visual.current_condition_size_pt == 12);
    CHECK(c.visual.show_seconds && !c.visual.use_24h && !c.visual.time_leading_zero && !c.visual.date_leading_zero);
    CHECK(c.location_label == "Spokane" && c.latitude == 47.6588 && c.longitude == -117.4260);
    CHECK(c.visual.forecast_days == 7 && !c.weather_file && c.temperature_unit == TemperatureUnit::Fahrenheit);
    CHECK(c.poll_seconds == 1500 && c.refresh_cooldown_seconds == 60);
    CHECK(c.visual.palette.time.r == 79.0 / 255 && c.visual.palette.background.r == 0);
    CHECK(c.visual.palette.date.b == 92.0 / 255 && c.visual.palette.weather_location.b == 86.0 / 255);
    CHECK(prepare_fonts(c, {0, 0, c.width, c.height}));
    CHECK(prepare_fonts(c, {0, 0, 240, 160}));
}
void strict_ini() {
    Workspace w;
    rejects([&] { parse(w, "[windows]\nwidth=480\n"); }, "unknown section");
    rejects([&] { parse(w, "[window]\nwidgets=2\n"); }, "unknown key");
    rejects([&] { parse(w, "[window]\nwidth=480\nwidth=500\n"); }, "duplicate key");
    rejects([&] { parse(w, "[window]\n[ window ]\n"); }, "duplicate section");
    rejects([&] { parse(w, "[window]\nwidth=480 # invalid\n"); }, "invalid or out-of-range integer");
    rejects([&] { parse(w, "[window]\nwidth=239\n"); }, "out-of-range");
    rejects([&] { parse(w, "[window]\nfullscreen=True\n"); }, "expected true or false");
    rejects([&] { parse(w, "[palette]\ntime=#0g0000\n"); }, "#RRGGBB");
    rejects([&] { parse(w, "[colors]\nweather_location=blue\n"); }, "#RRGGBB");
    const auto palette = parse(w, "[palette]\nweather_text=#abcdef\n[colors]\nweather_location=#123456\nweather_high=#654321\n").base.visual.palette;
    CHECK(palette.weather_location.b == 86.0 / 255 && palette.weather_location.r == 18.0 / 255);
    CHECK(palette.weather_text.r == 171.0 / 255 && palette.forecast_high.r == 101.0 / 255);
    rejects([&] { parse(w, "[palette]\nforecast_high=#112233\n[colors]\nweather_high=#445566\n"); }, "duplicate semantic palette key");
    CHECK(parse(w, "[preset.studio_dark]\ncolors.weather_location=#010203\n").select("studio_dark").visual.palette.weather_location.b == 3.0 / 255);
    rejects([&] { parse(w, "[display]\nforecast_day_size_pt=17\n"); }, "out-of-range integer");
    rejects([&] { parse(w, "[display]\nweather_temp_size_pt=29\n"); }, "out-of-range integer");
    CHECK(parse(w, "[display]\nweather_temp_size_pt=24\n[preset.compact_text]\nweather_temp_size_pt=25\n").select("compact_text").visual.weather_temp_size_pt == 25);
    CHECK(parse(w, "[preset.compact_text]\nforecast_day_size_pt=11\n").select("compact_text").visual.forecast_day_size_pt == 11);
    rejects([&] { parse(w, "\xef\xbb\xbf[display]\n"); }, "BOM");
    rejects([&] { parse(w, "[location]\nlabel=\xc0\xaf\n"); }, "UTF-8");
    rejects([&] { parse(w, "[display]\rshow_icons=false\n"); }, "unexpected CR");
    rejects([&] { parse(w, "[presets]\ninitial=compact_text\norder=studio_dark\n", "studio_dark"); }, "initial preset must be in order");
    CHECK(parse(w, " # whole-line comment\r\n[ display ]\r\nshow_seconds = false\r\n").base.visual.show_seconds == false);
}
void location_and_policy() {
    Workspace w;
    rejects([&] { parse(w, "[location]\nlatitude=47.66\n"); }, "supplied together");
    rejects([&] { parse(w, "[location]\nlatitude=90.1\nlongitude=0\n"); }, "out-of-range coordinate");
    rejects([&] { parse(w, "[location]\nlatitude=nan\nlongitude=0.0\n"); }, "invalid decimal");
    rejects([&] { parse(w, "[location]\nmode=query\n"); }, "query mode needs");
    const auto unresolved = parse(w, "[location]\nmode=query\nquery=Spokane\n").base;
    CHECK(!unresolved.latitude && !unresolved.longitude);
    rejects([&] { make_provider(unresolved); }, "needs an explicit latitude/longitude pair");
    auto c = parse(w, "[location]\nmode=query\nlatitude=-90\nlongitude=180\n").base;
    CHECK(c.latitude == -90.0 && c.longitude == 180.0 && c.location_label.empty() && !make_provider(c));
    c.provider = "open_meteo"; c.commercial_redistribution = true;
    rejects([&] { make_provider(c); }, "not a file weather provider");
    rejects([&] { parse(w, "[weather]\npoll_seconds=3600\nstale_seconds=3600\n"); }, "poll_seconds < stale_seconds");
}
void display_formats() {
    Visual f;
    auto t = parse_civil_time("2026-01-09T00:05:06");
    CHECK(en::time(t, f) == "12:05:06 AM" && en::date(t, f) == "1/9/2026");
    t.tm_hour = 12;
    CHECK(en::time(t, f) == "12:05:06 PM");
    f.time_leading_zero = f.date_leading_zero = true;
    t.tm_hour = 4;
    CHECK(en::time(t, f) == "04:05:06 AM" && en::date(t, f) == "01/09/2026");
    f.use_24h = true; f.show_seconds = false;
    CHECK(en::time(t, f) == "04:05");
    t.tm_hour = 0;
    CHECK(en::time(t, f) == "00:05");
}
void preset_transaction() {
    Workspace w;
    const auto all = parse(w, "[display]\nshow_seconds=false\n[presets]\norder=studio_dark,compact_text,bad\n[preset.bad]\nfont_family=NoSuchExactTestFamily\n");
    CHECK(!all.select("compact_text").visual.show_icons && !all.select("compact_text").visual.show_seconds);
    rejects([&] { parse(w, "[preset.foo]\nforecast_days=3\ndisplay.forecast_days=5\n"); }, "duplicate semantic");
    FakeClock clock;
    ClockWeatherEngine e(clock, all.select(all.initial));
    auto prepare = [](const Config& c) { prepare_fonts(c, {0, 0, 480, 320}); };
    CHECK(e.cycle_preset(all, prepare) && e.state().compact && e.config().preset == "compact_text");
    CHECK(!e.cycle_preset(all, prepare) && e.state().compact && e.config().preset == "compact_text");
    CHECK(e.state().toast.find("font family not found") != std::string::npos);
    CHECK(e.generation() == 1);
}
void reload_rollback() {
    Workspace w;
    FakeClock clock;
    ConfigSource source{w.write("reload.conf", "[display]\nfont_family=NoSuchExactTestFamily\n"), "studio_dark", false};
    Config original;
    auto initial = std::make_shared<WeatherSnapshot>();
    initial->wmo = 2;
    ClockWeatherEngine e(clock, original, initial);
    e.toggle_compact();
    const auto reload = [&] {
        auto candidate = load_config(source).select(*source.cli_preset);
        prepare_fonts(candidate, {0, 0, 480, 320});
        return ReloadCandidate{candidate, {}};
    };
    CHECK(!e.reload(reload));
    CHECK(e.state().weather == initial && e.state().compact && e.generation() == 1);
    CHECK(e.state().reload_status.find("font family not found") != std::string::npos);
    w.write("reload.conf", "[display]\nmargin_top_px=64\n");
    CHECK(!e.reload(reload) && e.state().reload_status.find("extents") != std::string::npos && e.generation() == 1);
    w.write("reload.conf", "[window]\nwidth=800\n[display]\nshow_seconds=false\n");
    CHECK(e.reload(reload));
    CHECK(e.generation() == 2 && !e.state().compact && !e.state().weather && !e.config().fullscreen && e.config().width == 800);
    CHECK(e.state().reload_status == en::deferred);
}
}
int main() {
    return run({{"compiled defaults and exact Pango faces", defaults}, {"strict INI and hidden invalid values", strict_ini},
                {"coordinates and offline policy", location_and_policy}, {"leading zeros, midnight and noon", display_formats},
                {"preset inheritance and rollback", preset_transaction}, {"transactional R rollback and retry", reload_rollback}});
}
