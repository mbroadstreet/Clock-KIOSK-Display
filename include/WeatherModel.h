#pragma once

#include "Config.h"
#include <chrono>
#include <ctime>
#include <memory>
#include <string_view>

namespace clockdisplay {
using WallTime = std::chrono::system_clock::time_point;
using MonoTime = std::chrono::steady_clock::time_point;
struct WeatherLocation {
    double latitude, longitude;
    std::string name, zone;
    bool cached = false;
};
struct DailyWeather {
    std::string iso_date;
    int wmo;
    double high, low;
    int precipitation_probability;
};
struct WeatherSnapshot {
    std::string observation_iso, zone;
    std::optional<int> utc_offset_seconds;
    WallTime fetched_wall;
    MonoTime fetched_mono;
    double latitude, longitude;
    TemperatureUnit units;
    double temperature, wind;
    int wmo;
    bool is_day;
    std::vector<DailyWeather> daily;
    bool from_cache = false, open_meteo_attribution = true;
    std::chrono::seconds age_at_seed{0};
};
using Snapshot = std::shared_ptr<const WeatherSnapshot>;
struct CivilDate { int year, month, day; };
CivilDate parse_iso_date(std::string_view iso);
long long days_since_epoch(CivilDate date);
int weekday_from_iso(std::string_view iso);
std::tm parse_civil_time(std::string_view iso);
}
