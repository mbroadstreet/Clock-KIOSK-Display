#pragma once

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace clockdisplay {
struct Color {
    double r, g, b;
    constexpr explicit Color(unsigned rgb)
        : r((rgb >> 16 & 255) / 255.0), g((rgb >> 8 & 255) / 255.0), b((rgb & 255) / 255.0) {}
};
struct Palette {
    Color background{0x000000}, time{0x4f6475}, date{0x464c5c}, weather_text{0x757475}, weather_location{0x464c56};
    Color weather_badge{0x8d5126}, forecast_high{0x806f6e}, forecast_low{0x717682};
    Color icon_sun{0x8d5126}, icon_moon{0x5c5a80}, icon_cloud{0x828282}, icon_rain{0x446478}, icon_snow{0xb7b6b7};
};
struct Visual {
    static constexpr int current_condition_size_pt = 12; // Band 2B only; not an INI key.
    std::string locale = "en", font_family = "Liberation Sans";
    bool show_seconds = true, use_24h = false, time_leading_zero = false, date_leading_zero = false;
    int margin_top_px = 12, time_size_pt = 35, date_size_pt = 24, forecast_day_size_pt = 10;
    int weather_temp_size_pt = 26, forecast_days = 7, toast_seconds = 4;
    bool show_icons = true, show_moon_phase = true, alt_moon = false, twotone = true;
    Palette palette;
};
enum class TemperatureUnit { Fahrenheit, Celsius };
struct Config {
    int width = 480, height = 320;
    bool fullscreen = true;
    Visual visual;
    bool query_mode = false;
    std::optional<double> latitude = 47.6588, longitude = -117.4260;
    std::string query, country_code, location_label = "Spokane";
    std::string provider = "file";
    std::optional<std::filesystem::path> weather_file;
    TemperatureUnit temperature_unit = TemperatureUnit::Fahrenheit;
    int poll_seconds = 1500, refresh_cooldown_seconds = 60, stale_seconds = 3600, expire_seconds = 21600;
    bool commercial_redistribution = false;
    std::string preset = "studio_dark";
};
struct ConfigSource {
    // Resolved once at startup; R never discovers a different file.
    std::optional<std::filesystem::path> file;
    std::optional<std::string> cli_preset;
    std::optional<bool> cli_fullscreen;
};
struct ConfigSet {
    Config base;
    std::vector<std::string> order{"studio_dark", "compact_text"};
    std::string initial;
    std::map<std::string, std::map<std::string, std::string>> overrides;
    Config select(const std::string& id) const;
};
// Syntax/semantic stage; callers prepare fonts and provider before publishing.
ConfigSet load_config(const ConfigSource& source);
ConfigSource resolve_source(ConfigSource explicit_source);
}
