#include "WeatherProvider.h"
#include "LocalFile.h"
#include "nlohmann/json.hpp"

#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>
#include <utility>

namespace clockdisplay {
namespace {
using Json = nlohmann::json;
[[noreturn]] void bad(const char* field) { throw std::runtime_error(std::string("invalid weather field: ") + field); }
double number(const Json& value, const char* field, double lo, double hi) {
    if (!value.is_number()) bad(field);
    const auto n = value.get<double>();
    if (!std::isfinite(n) || n < lo || n > hi) bad(field);
    return n;
}
int integer(const Json& value, const char* field, int lo, int hi) {
    if (!value.is_number_integer()) bad(field);
    return static_cast<int>(number(value, field, lo, hi));
}
int wmo(const Json& n) { return integer(n, "weather_code", 0, std::numeric_limits<int>::max()); }
std::string text(const Json& value, const char* field) {
    if (!value.is_string()) bad(field);
    auto s = value.get<std::string>();
    if (s.empty() || s.size() > 128) bad(field);
    for (unsigned char c : s) if (c < 0x20 || c == 0x7f) bad(field);
    return s;
}
double temp(const Json& value, const char* field, const Json& units, TemperatureUnit output) {
    const auto u = text(units.at(field), field);
    auto n = number(value, field, -200, 250);
    if (u == "\u00b0F") n = (n - 32) * 5 / 9;
    else if (u != "\u00b0C") bad(field);
    return output == TemperatureUnit::Celsius ? n : n * 9 / 5 + 32;
}
double wind(const Json& value, const Json& units, TemperatureUnit output) {
    constexpr auto field = "wind_speed_10m";
    const auto u = text(units.at(field), field);
    auto n = number(value, field, 0, 1000);
    if (u == "mph" || u == "mp/h") n *= 1.609344;
    else if (u == "m/s") n *= 3.6;
    else if (u == "kn") n *= 1.852;
    else if (u != "km/h" && u != "kmh") bad(field);
    return output == TemperatureUnit::Celsius ? n : n / 1.609344;
}
WeatherSnapshot parse(std::string_view input, TemperatureUnit output) {
    std::vector<std::set<std::string>> keys;
    const auto root = Json::parse(input, [&](int depth, Json::parse_event_t event, Json& item) {
        if (depth > 32) throw std::runtime_error("weather JSON is nested too deeply");
        if (event == Json::parse_event_t::object_start) keys.emplace_back();
        if (event == Json::parse_event_t::key && !keys.back().insert(item.get<std::string>()).second)
            throw std::runtime_error("duplicate weather JSON key");
        if (event == Json::parse_event_t::object_end) keys.pop_back();
        return true;
    });
    WeatherSnapshot s{};
    s.units = output;
    s.latitude = number(root.at("latitude"), "latitude", -90, 90);
    s.longitude = number(root.at("longitude"), "longitude", -180, 180);
    s.zone = text(root.at("timezone"), "timezone");
    if (root.contains("utc_offset_seconds")) s.utc_offset_seconds = integer(root.at("utc_offset_seconds"), "utc_offset_seconds", -50400, 50400);
    if (root.contains("open_meteo_attribution")) {
        if (!root.at("open_meteo_attribution").is_boolean()) bad("open_meteo_attribution");
        s.open_meteo_attribution = root.at("open_meteo_attribution").get<bool>();
    }
    const auto& now = root.at("current");
    const auto& units = root.at("current_units");
    s.observation_iso = text(now.at("time"), "current.time");
    parse_civil_time(s.observation_iso);
    s.temperature = temp(now.at("temperature_2m"), "temperature_2m", units, output);
    s.wind = wind(now.at("wind_speed_10m"), units, output);
    s.wmo = wmo(now.at("weather_code"));
    s.is_day = integer(now.at("is_day"), "is_day", 0, 1) == 1;
    const auto& daily = root.at("daily");
    const auto& du = root.at("daily_units");
    constexpr auto max_key = "temperature_2m_max", min_key = "temperature_2m_min";
    const auto& dates = daily.at("time");
    const auto& codes = daily.at("weather_code");
    const auto& highs = daily.at(max_key);
    const auto& lows = daily.at(min_key);
    const auto& precip = daily.at("precipitation_probability_max");
    if (!dates.is_array() || dates.empty() || dates.size() > 7) bad("daily.time");
    for (const auto* array : {&codes, &highs, &lows, &precip})
        if (!array->is_array() || array->size() != dates.size()) bad("daily array lengths");
    if (text(du.at("precipitation_probability_max"), "precipitation units") != "%") bad("precipitation units");
    long long last_day = 0;
    for (std::size_t i = 0; i < dates.size(); ++i) {
        auto date = text(dates[i], "daily.time");
        const auto day = days_since_epoch(parse_iso_date(date));
        if (i && day != last_day + 1) bad("daily dates must be contiguous and ordered");
        last_day = day;
        const auto hi = temp(highs[i], max_key, du, output), lo = temp(lows[i], min_key, du, output);
        if (hi < lo) bad("daily high below low");
        s.daily.push_back({std::move(date), wmo(codes[i]), hi, lo, integer(precip[i], "precipitation_probability_max", 0, 100)});
    }
    return s;
}
WeatherSnapshot load(const std::filesystem::path& path, TemperatureUnit units) {
    try { return parse(read_local_file(path, 256 * 1024), units); }
    catch (const std::exception& e) { throw std::runtime_error("weather input rejected: " + std::string(e.what())); }
}
}
WeatherSnapshot parse_weather(std::string_view input, TemperatureUnit units) { return parse(input, units); }
FileWeatherProvider::FileWeatherProvider(std::filesystem::path path, TemperatureUnit units) : path_(std::move(path)), units_(units) {}
Snapshot FileWeatherProvider::fetch() const {
    auto s = load(path_, units_);
    s.fetched_wall = std::chrono::system_clock::now();
    s.fetched_mono = std::chrono::steady_clock::now();
    return std::make_shared<const WeatherSnapshot>(std::move(s));
}
Snapshot FileWeatherProvider::load_at(WallTime wall, MonoTime mono) const {
    auto s = load(path_, units_);
    s.fetched_wall = wall; s.fetched_mono = mono;
    return std::make_shared<const WeatherSnapshot>(std::move(s));
}
std::shared_ptr<const IWeatherProvider> make_provider(const Config& c) {
    if (c.provider != "file") throw std::runtime_error("not a file weather provider");
    if (!c.latitude || !c.longitude) throw std::runtime_error("file provider needs an explicit latitude/longitude pair in query mode");
    if (!c.weather_file) return {};
    return std::make_shared<FileWeatherProvider>(*c.weather_file, c.temperature_unit);
}
}
