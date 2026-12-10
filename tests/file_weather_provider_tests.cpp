#include "Test.h"
#include "LocalFile.h"
#include "Strings.h"
#include "WeatherProvider.h"
#include "WeatherWorker.h"

#include <cmath>
#include <sys/stat.h>

using namespace test;

namespace {
std::filesystem::path fixtures;
std::string reference() { return read_local_file(fixtures / "spokane-reference.json", 4096); }
void normalized() {
    FakeClock t;
    const auto path = fixtures / "spokane-reference.json";
    const auto s = FileWeatherProvider(path, TemperatureUnit::Fahrenheit).load_at(t.wall, t.mono);
    CHECK(s->fetched_wall == t.wall && s->fetched_mono == t.mono && !s->from_cache && !s->open_meteo_attribution);
    CHECK(s->temperature == 37 && s->wind == 5 && s->wmo == 2 && !s->is_day);
    CHECK(s->latitude == 47.66 && s->longitude == -117.43 && s->zone == "America/Los_Angeles");
    CHECK(s->observation_iso == "2026-12-09T04:15:50" && s->utc_offset_seconds == -28800);
    CHECK(s->daily.size() == 7 && s->daily[0].high == 50 && s->daily[1].low == 39 && s->daily[6].precipitation_probability == 80);
    const auto c = FileWeatherProvider(path, TemperatureUnit::Celsius).fetch();
    CHECK(std::abs(c->temperature - 25.0 / 9) < 1e-9 && std::abs(c->wind - 8.04672) < 1e-9);
    Workspace w;
    auto text = reference();
    const auto flag = text.find("  \"open_meteo_attribution\": false,\n");
    CHECK(flag != std::string::npos);
    text.erase(flag, std::string_view("  \"open_meteo_attribution\": false,\n").size());
    const auto derived = FileWeatherProvider(w.write("derived.json", text), TemperatureUnit::Fahrenheit).fetch();
    CHECK(derived->open_meteo_attribution);
}
void wind_unit_aliases() {
    Workspace w;
    constexpr std::string_view field = "\"wind_speed_10m\": \"mph\"";
    for (const auto* unit : {"mph", "mp/h", "kmh", "km/h"}) {
        auto body = reference();
        const auto at = body.find(field);
        CHECK(at != std::string::npos);
        body.replace(at, field.size(), std::string("\"wind_speed_10m\": \"") + unit + '"');
        const auto path = w.write("wind.json", body);
        const bool imperial = std::string_view(unit).substr(0, 1) == "m";
        const auto f = FileWeatherProvider(path, TemperatureUnit::Fahrenheit).fetch();
        const auto c = FileWeatherProvider(path, TemperatureUnit::Celsius).fetch();
        CHECK(std::abs(f->wind - (imperial ? 5 : 5 / 1.609344)) < 1e-9);
        CHECK(std::abs(c->wind - (imperial ? 5 * 1.609344 : 5)) < 1e-9);
    }
}
void malformed() {
    Workspace w;
    const auto open = [](auto path) { return FileWeatherProvider(path, TemperatureUnit::Fahrenheit).fetch(); };
    rejects([&] { open(fixtures / "malformed-weather.json.invalid"); }, "parse error");
    rejects([&] { open(fixtures / "incomplete-weather.json"); }, "'daily' not found");
    rejects([&] { open(w.dir / "absent"); }, "cannot open");
    rejects([&] { open(w.dir); }, "not a regular file");
    CHECK(::mkfifo((w.dir / "fifo").c_str(), 0600) == 0);
    rejects([&] { open(w.dir / "fifo"); }, "not a regular file");
    rejects([&] { open(w.write("large.json", std::string(256 * 1024 + 1, ' '))); }, "file too large");
    auto payload = reference();
    const auto place = payload.find("\"latitude\":");
    CHECK(place != std::string::npos);
    payload.insert(place, "\"latitude\": 0, ");
    rejects([&] { open(w.write("duplicate.json", payload)); }, "duplicate weather JSON key");
    payload = reference();
    const auto date = payload.find("2026-12-12");
    CHECK(date != std::string::npos);
    payload.replace(date, 10, "2026-12-13");
    rejects([&] { open(w.write("unordered.json", payload)); }, "contiguous and ordered");
    payload = reference();
    const auto codes = payload.find("[61, 61, 71, 0, 71, 71, 71]");
    CHECK(codes != std::string::npos);
    payload.replace(codes, std::string_view("[61, 61, 71, 0, 71, 71, 71]").size(), "[0]");
    rejects([&] { open(w.write("short.json", payload)); }, "daily array lengths");
}
void iso_dates() {
    const auto s = FileWeatherProvider(fixtures / "spokane-reference.json", TemperatureUnit::Fahrenheit).fetch();
    constexpr std::string_view labels[] = {"Wed", "Thu", "Fri", "Sat", "Sun", "Mon", "Tue"};
    for (unsigned i = 0; i < 7; ++i) CHECK(en::weekday(weekday_from_iso(s->daily.at(i).iso_date)) == labels[i]);
    CHECK(weekday_from_iso("1970-01-01") == 4 && weekday_from_iso("1969-12-31") == 3);
    CHECK(weekday_from_iso("2024-02-29") == 4);
    rejects([] { weekday_from_iso("2026-02-29"); }, "invalid ISO day");
}
struct Notices {
    std::mutex m;
    std::condition_variable cv;
    unsigned count = 0;
    void notify() { { std::lock_guard<std::mutex> l(m); ++count; } cv.notify_one(); }
    void wait(unsigned n) {
        std::unique_lock<std::mutex> l(m);
        CHECK(cv.wait_for(l, seconds(5), [&] { return count >= n; }));
    }
};
void refresh_recovery() {
    Workspace w;
    const auto data = reference();
    Config cfg;
    cfg.weather_file = w.write("reload.json", data);
    const auto provider = make_provider(cfg);
    Notices notices;
    WeatherWorker worker([&] { notices.notify(); });
    const auto first = worker.prepare(provider);
    FakeClock clock;
    ClockWeatherEngine engine(clock, cfg, first);
    worker.configure(provider, cfg.poll_seconds, engine.generation());
    w.write("reload.json", "{broken");
    CHECK(engine.request_weather()); worker.request(); notices.wait(1);
    auto result = worker.take();
    CHECK(result && !result->snapshot);
    engine.weather_result(result->generation, result->snapshot);
    CHECK(engine.state().weather == first && engine.state().toast == en::refresh_failed);
    clock.advance(seconds(60));
    auto replacement = data;
    const auto at = replacement.find("\"temperature_2m\": 37");
    CHECK(at != std::string::npos);
    replacement.replace(at, std::string_view("\"temperature_2m\": 37").size(), "\"temperature_2m\": 42");
    w.write("reload.json", replacement);
    CHECK(engine.request_weather()); worker.request(); notices.wait(2);
    result = worker.take();
    CHECK(result && result->snapshot && result->snapshot != first);
    engine.weather_result(result->generation, result->snapshot);
    CHECK(engine.state().weather->temperature == 42);
}
void periodic_refresh() {
    Notices notices;
    WeatherWorker worker([&] { notices.notify(); });
    auto provider = std::make_shared<FileWeatherProvider>(fixtures / "spokane-reference.json", TemperatureUnit::Fahrenheit);
    worker.configure(provider, 1, 12); // worker timer test; production INI cadence has a 60s minimum
    notices.wait(1);
    const auto result = worker.take();
    CHECK(result && result->generation == 12 && result->snapshot && result->snapshot->temperature == 37);
}
}
int main(int argc, char** argv) {
    if (argc != 2) return 2;
    fixtures = argv[1];
    return run({{"Open-Meteo schema and unit normalization", normalized}, {"imperial and metric wind label aliases", wind_unit_aliases},
                {"malformed, incomplete, oversized and nonregular inputs", malformed},
                {"civil ISO weekdays including leap days", iso_dates}, {"W worker fail-closed and later recovery", refresh_recovery},
                {"worker periodic wake and tagged result", periodic_refresh}});
}
