#include "Strings.h"

#include <array>

namespace clockdisplay::en {
std::string_view weekday(int index) {
    constexpr std::array<std::string_view, 7> days{{"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"}};
    return index >= 0 && index < 7 ? days[static_cast<unsigned>(index)] : placeholder;
}
std::string_view condition(int code) {
    switch (code) {
    case 0: return "clear sky";
    case 1: return "mainly clear";
    case 2: return "scattered clouds"; // studio_dark reference wording for the partly cloudy WMO class
    case 3: return "overcast";
    case 45: return "fog";
    case 48: return "rime fog";
    case 51: return "light drizzle";
    case 53: return "drizzle";
    case 55: return "heavy drizzle";
    case 56: return "light freezing drizzle";
    case 57: return "freezing drizzle";
    case 61: return "light rain";
    case 63: return "rain";
    case 65: return "heavy rain";
    case 66: return "light freezing rain";
    case 67: return "freezing rain";
    case 71: return "light snow";
    case 73: return "snow";
    case 75: return "heavy snow";
    case 77: return "snow grains";
    case 80: return "light rain showers";
    case 81: return "rain showers";
    case 82: return "heavy rain showers";
    case 85: return "snow showers";
    case 86: return "heavy snow showers";
    case 95: return "thunderstorm";
    case 96: return "thunderstorm with hail";
    case 99: return "thunderstorm with heavy hail";
    default: return unavailable;
    }
}
static std::string pad(int n, bool enabled) { return (enabled && n < 10 ? "0" : "") + std::to_string(n); }
std::string time(const std::tm& t, const Visual& f) {
    const int hour = f.use_24h ? t.tm_hour : (t.tm_hour + 11) % 12 + 1;
    auto out = pad(hour, f.time_leading_zero) + ':' + pad(t.tm_min, true);
    if (f.show_seconds) out += ':' + pad(t.tm_sec, true);
    if (!f.use_24h) out += t.tm_hour < 12 ? " AM" : " PM";
    return out;
}
std::string date(const std::tm& t, const Visual& f) {
    return pad(t.tm_mon + 1, f.date_leading_zero) + '/' + pad(t.tm_mday, f.date_leading_zero) + '/' + std::to_string(t.tm_year + 1900);
}
}
