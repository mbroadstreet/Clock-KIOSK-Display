#include "WeatherModel.h"

#include <array>
#include <stdexcept>

namespace clockdisplay {
namespace {
int numeric(std::string_view v) {
    int n = 0;
    for (auto c : v) {
        if (c < '0' || c > '9') throw std::runtime_error("expected ISO digits");
        n = n * 10 + c - '0';
    }
    return n;
}
}
CivilDate parse_iso_date(std::string_view s) {
    if (s.size() != 10 || s[4] != '-' || s[7] != '-') throw std::runtime_error("expected YYYY-MM-DD");
    const CivilDate out{numeric(s.substr(0, 4)), numeric(s.substr(5, 2)), numeric(s.substr(8, 2))};
    constexpr std::array<int, 12> month_days{{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31}};
    if (out.year < 1 || out.month < 1 || out.month > 12 || out.day < 1) throw std::runtime_error("invalid ISO date");
    const bool leap = out.year % 4 == 0 && (out.year % 100 != 0 || out.year % 400 == 0);
    if (out.day > month_days[static_cast<unsigned>(out.month - 1)] + (out.month == 2 && leap)) throw std::runtime_error("invalid ISO day");
    return out;
}
long long days_since_epoch(CivilDate d) {
    // Count days from the March start of a Gregorian 400-year era.
    const long long year = d.year - (d.month <= 2);
    const long long era = (year >= 0 ? year : year - 399) / 400;
    const long long yoe = year - era * 400;
    const long long doy = (153 * (d.month + (d.month > 2 ? -3 : 9)) + 2) / 5 + d.day - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}
int weekday_from_iso(std::string_view iso) {
    const auto n = (days_since_epoch(parse_iso_date(iso)) + 4) % 7;
    return static_cast<int>((n + 7) % 7);
}
std::tm parse_civil_time(std::string_view s) {
    if ((s.size() != 19 && s.size() != 16) || s[10] != 'T' || s[13] != ':' ||
        (s.size() == 19 && s[16] != ':')) throw std::runtime_error("expected ISO YYYY-MM-DDTHH:MM[:SS]");
    const auto d = parse_iso_date(s.substr(0, 10));
    std::tm t{};
    t.tm_year = d.year - 1900; t.tm_mon = d.month - 1; t.tm_mday = d.day;
    t.tm_hour = numeric(s.substr(11, 2)); t.tm_min = numeric(s.substr(14, 2));
    t.tm_sec = s.size() == 19 ? numeric(s.substr(17, 2)) : 0;
    if (t.tm_hour > 23 || t.tm_min > 59 || t.tm_sec > 59) throw std::runtime_error("invalid ISO time");
    t.tm_isdst = -1;
    return t;
}
}
