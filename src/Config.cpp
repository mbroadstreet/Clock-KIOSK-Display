#include "Config.h"
#include "LocalFile.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace clockdisplay {
namespace {
using S = std::string;
using SV = std::string_view;
[[noreturn]] void bad(const S& reason) { throw std::runtime_error(reason); }
S trim(SV s) {
    const auto a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t");
    return a == SV::npos ? S{} : S(s.substr(a, b - a + 1));
}
bool digit(char c) { return c >= '0' && c <= '9'; }
bool lower(char c) { return c >= 'a' && c <= 'z'; }
bool id(const S& s) {
    return !s.empty() && s.size() <= 32 && lower(s[0]) &&
        std::all_of(s.begin(), s.end(), [](char c) { return lower(c) || digit(c) || c == '_'; });
}
std::size_t utf8_count(SV s) {
    std::size_t count = 0;
    for (std::size_t i = 0; i < s.size(); ++count) {
        const unsigned a = static_cast<unsigned char>(s[i++]);
        if (a < 0x80) {
            if (a < 0x20 && a != '\n' && a != '\r' && a != '\t') bad("invalid control byte");
            if (a == 0x7f) bad("invalid control byte");
            continue;
        }
        const unsigned n = a >= 0xc2 && a <= 0xdf ? 1 : a >= 0xe0 && a <= 0xef ? 2 : a >= 0xf0 && a <= 0xf4 ? 3 : 0;
        if (!n || n > s.size() - i) bad("invalid UTF-8");
        unsigned cp = a & ((1u << (6 - n)) - 1u);
        for (unsigned j = 0; j < n; ++j) {
            const unsigned b = static_cast<unsigned char>(s[i++]);
            if ((b & 0xc0) != 0x80) bad("invalid UTF-8");
            cp = (cp << 6) | (b & 63);
        }
        if ((n == 2 && cp < 0x800) || (n == 3 && cp < 0x10000) || cp > 0x10ffff ||
            (0xd800 <= cp && cp <= 0xdfff) || cp == 0xfeff) bad("invalid UTF-8 or BOM");
    }
    return count;
}
int integer(const S& s, int lo, int hi) {
    int n = 0;
    const auto res = std::from_chars(s.data(), s.data() + s.size(), n);
    if (res.ec != std::errc{} || res.ptr != s.data() + s.size() || n < lo || n > hi) bad("invalid or out-of-range integer");
    return n;
}
double decimal(const S& s, double bound) {
    std::size_t i = !s.empty() && (s[0] == '+' || s[0] == '-');
    bool any = false;
    while (i < s.size() && digit(s[i])) { ++i; any = true; }
    if (i < s.size() && s[i] == '.') {
        ++i;
        while (i < s.size() && digit(s[i])) { ++i; any = true; }
    }
    if (!any || i != s.size()) bad("invalid decimal coordinate");
    std::istringstream in(s);
    in.imbue(std::locale::classic());
    double n = 0;
    if (!(in >> n) || !std::isfinite(n) || std::abs(n) > bound) bad("out-of-range coordinate");
    return n;
}
bool choice(const S& s, SV yes, SV no) {
    if (s == yes) return true;
    if (s == no) return false;
    bad("expected " + S(yes) + " or " + S(no));
}
bool boolean(const S& s) { return choice(s, "true", "false"); }
Color color(const S& s) {
    if (s.size() != 7 || s.front() != '#') bad("expected #RRGGBB");
    unsigned n = 0;
    const auto res = std::from_chars(s.data() + 1, s.data() + 7, n, 16);
    if (res.ec != std::errc{} || res.ptr != s.data() + 7) bad("expected #RRGGBB");
    return Color(n);
}
const std::map<S, Color Palette::*> colors = {
    {"background", &Palette::background}, {"time", &Palette::time}, {"date", &Palette::date},
    {"weather_location", &Palette::weather_location}, {"weather_text", &Palette::weather_text}, {"weather_badge", &Palette::weather_badge},
    {"forecast_high", &Palette::forecast_high}, {"forecast_low", &Palette::forecast_low},
    {"icon_sun", &Palette::icon_sun}, {"icon_moon", &Palette::icon_moon}, {"icon_cloud", &Palette::icon_cloud},
    {"icon_rain", &Palette::icon_rain}, {"icon_snow", &Palette::icon_snow}
};
S palette_key(const S& key) {
    if (key == "weather_high") return "forecast_high";
    if (key == "weather_low") return "forecast_low";
    return key;
}
void visual_value(Visual& v, const S& canonical, const S& value) {
    auto key = canonical.substr(canonical.find('.') + 1);
    if (canonical.compare(0, 8, "palette.") == 0) {
        const auto it = colors.find(key);
        if (it == colors.end()) bad("unknown palette key");
        v.palette.*(it->second) = color(value);
    } else if (canonical.compare(0, 8, "display.") != 0) bad("unknown visual section");
    else if (key == "locale") { if (value != "en") bad("only en is supported"); }
    else if (key == "font_family") { if (value.empty()) bad("empty font family"); v.font_family = value; }
    else if (key == "show_seconds") v.show_seconds = boolean(value);
    else if (key == "use_24h") v.use_24h = boolean(value);
    else if (key == "time_leading_zero") v.time_leading_zero = boolean(value);
    else if (key == "date_leading_zero") v.date_leading_zero = boolean(value);
    else if (key == "margin_top_px") v.margin_top_px = integer(value, 0, 64);
    else if (key == "time_size_pt") v.time_size_pt = integer(value, 8, 96);
    else if (key == "date_size_pt") v.date_size_pt = integer(value, 8, 96);
    else if (key == "forecast_day_size_pt") v.forecast_day_size_pt = integer(value, 8, 16);
    else if (key == "weather_temp_size_pt") v.weather_temp_size_pt = integer(value, 8, 28);
    else if (key == "forecast_days") {
        v.forecast_days = integer(value, 0, 7);
        if (v.forecast_days != 0 && v.forecast_days != 3 && v.forecast_days != 5 && v.forecast_days != 7) bad("expected 0, 3, 5 or 7");
    } else if (key == "show_icons") v.show_icons = boolean(value);
    else if (key == "show_moon_phase") v.show_moon_phase = boolean(value);
    else if (key == "moon_icon_style") v.alt_moon = choice(value, "alt", "outline");
    else if (key == "icon_color_mode") v.twotone = choice(value, "twotone", "single");
    else if (key == "toast_seconds") v.toast_seconds = integer(value, 1, 30);
    else bad("unknown display key");
}
bool builtin(const S& name) { return name == "studio_dark" || name == "compact_text"; }
std::vector<S> preset_order(const S& value) {
    if (value.empty()) return {};
    std::vector<S> result;
    std::size_t start = 0;
    while (true) {
        const auto comma = value.find(',', start);
        auto token = trim(SV(value).substr(start, comma == S::npos ? comma : comma - start));
        if (!id(token) || result.size() == 16 || std::find(result.begin(), result.end(), token) != result.end()) bad("invalid preset order");
        result.push_back(std::move(token));
        if (comma == S::npos) return result;
        start = comma + 1;
    }
}
struct Parser {
    ConfigSet result;
    std::set<S> sections, keys, palette_keys;
    S section;
    bool latitude = false, longitude = false, label = false, initial = false;
    void line(const S& s) {
        if (s.empty() || s.front() == '#' || s.front() == ';') return;
        if (s.front() == '[') {
            if (s.back() != ']') bad("malformed section");
            section = trim(SV(s).substr(1, s.size() - 2));
            if (section != "window" && section != "display" && section != "palette" && section != "colors" && section != "location" &&
                section != "weather" && section != "presets" && !(section.compare(0, 7, "preset.") == 0 && id(section.substr(7)))) bad("unknown section");
            if (!sections.insert(section).second) bad("duplicate section");
            keys.clear();
            if (section.compare(0, 7, "preset.") == 0) result.overrides[section.substr(7)];
            return;
        }
        const auto eq = s.find('=');
        if (section.empty() || eq == S::npos) bad("expected key = value under a section");
        const auto k = trim(SV(s).substr(0, eq));
        const auto v = trim(SV(s).substr(eq + 1));
        if (v.size() >= 2 && (v.front() == '\'' || v.front() == '"') && v.front() == v.back()) bad("quoted values are not supported");
        if (!keys.insert(k).second) bad("duplicate key " + k);
        try { assign(k, v); }
        catch (const std::runtime_error& e) { bad('[' + section + "]." + k + ": " + e.what()); }
    }
    void assign(const S& k, const S& v) {
        auto& c = result.base;
        if (section == "display") visual_value(c.visual, section + '.' + k, v);
        else if (section == "palette" || section == "colors") {
            const auto key = palette_key(k);
            if (!palette_keys.insert(key).second) bad("duplicate semantic palette key");
            visual_value(c.visual, "palette." + key, v);
        } else if (section.compare(0, 7, "preset.") == 0) {
            auto canonical = k;
            if (k.find('.') == S::npos) canonical = colors.count(palette_key(k)) ? "palette." + palette_key(k) : "display." + k;
            else if (k.compare(0, 7, "colors.") == 0) canonical = "palette." + palette_key(k.substr(7));
            else if (k.compare(0, 8, "palette.") == 0) canonical = "palette." + palette_key(k.substr(8));
            if (canonical == "display.locale") bad("locale cannot be overridden by a preset");
            Visual syntax;
            visual_value(syntax, canonical, v);
            if (!result.overrides.at(section.substr(7)).emplace(canonical, v).second) bad("duplicate semantic preset key");
        } else if (section == "window") {
            if (k == "width") c.width = integer(v, 240, 7680);
            else if (k == "height") c.height = integer(v, 160, 4320);
            else if (k == "fullscreen") c.fullscreen = boolean(v);
            else bad("unknown key");
        } else if (section == "location") {
            if (k == "mode") c.query_mode = choice(v, "query", "coordinates");
            else if (k == "latitude") { c.latitude = decimal(v, 90); latitude = true; }
            else if (k == "longitude") { c.longitude = decimal(v, 180); longitude = true; }
            else if (k == "query") { if (utf8_count(v) < 3 || utf8_count(v) > 100) bad("query must be 3–100 characters"); c.query = v; }
            else if (k == "country_code") {
                if (v.size() != 2 || v.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ") != S::npos)
                    bad("country_code must be two uppercase ASCII letters");
                c.country_code = v;
            }
            else if (k == "label") { if (v.empty() || utf8_count(v) > 48) bad("label must be 1–48 characters"); c.location_label = v; label = true; }
            else bad("unknown key");
        } else if (section == "weather") {
            if (k == "provider") { choice(v, "file", "open_meteo"); c.provider = v; }
            else if (k == "file_path") { if (v.empty()) bad("empty weather file path"); c.weather_file = std::filesystem::absolute(v); }
            else if (k == "temperature_unit") c.temperature_unit = choice(v, "fahrenheit", "celsius") ? TemperatureUnit::Fahrenheit : TemperatureUnit::Celsius;
            else if (k == "poll_seconds") c.poll_seconds = integer(v, 60, 86400);
            else if (k == "refresh_cooldown_seconds") c.refresh_cooldown_seconds = integer(v, 1, 3600);
            else if (k == "stale_seconds") c.stale_seconds = integer(v, 60, 604800);
            else if (k == "expire_seconds") c.expire_seconds = integer(v, 60, 604800);
            else if (k == "commercial_redistribution") c.commercial_redistribution = boolean(v);
            else bad("unknown key");
        } else if (k == "order") result.order = preset_order(v);
        else if (k == "initial") { if (!id(v)) bad("invalid initial preset"); result.initial = v; initial = true; }
        else bad("unknown key");
    }
    ConfigSet finish(const ConfigSource& source) {
        auto& c = result.base;
        if (latitude != longitude) bad("latitude and longitude must be supplied together");
        if (!latitude && c.query_mode) {
            c.latitude.reset(); c.longitude.reset();
            if (c.query.empty()) bad("query mode needs a query or a coordinate pair");
        }
        if (!label && ((c.query_mode && !latitude) || (latitude && (*c.latitude != 47.6588 || *c.longitude != -117.4260)))) c.location_label.clear();
        if (!(c.poll_seconds < c.stale_seconds && c.stale_seconds < c.expire_seconds)) bad("require poll_seconds < stale_seconds < expire_seconds");
        for (const auto& name : result.order) if (!builtin(name) && !result.overrides.count(name)) bad("undefined preset: " + name);
        const auto listed = [&](const S& name) { return std::find(result.order.begin(), result.order.end(), name) != result.order.end(); };
        if (initial && !listed(result.initial)) bad("initial preset must be in order");
        if (!initial && !result.order.empty()) result.initial = result.order.front();
        if (source.cli_preset) {
            const auto& name = *source.cli_preset;
            if (!id(name) || (!builtin(name) && !result.overrides.count(name))) bad("unknown CLI preset: " + name);
            result.initial = name;
        }
        if (source.cli_fullscreen) c.fullscreen = *source.cli_fullscreen;
        return std::move(result);
    }
};
}
Config ConfigSet::select(const S& name) const {
    Config c = base;
    c.preset = name;
    if (name == "compact_text") c.visual.show_icons = false;
    if (const auto it = overrides.find(name); it != overrides.end()) {
        for (const auto& item : it->second) visual_value(c.visual, item.first, item.second);
    } else if (!name.empty() && !builtin(name)) bad("unknown preset: " + name);
    return c;
}
ConfigSet load_config(const ConfigSource& source) {
    Parser p;
    if (source.file) {
        const auto data = read_local_file(*source.file, 256 * 1024);
        std::size_t start = 0, line_no = 0;
        try {
            utf8_count(data);
            while (start < data.size()) {
                ++line_no;
                const auto lf = data.find('\n', start);
                auto line = SV(data).substr(start, lf == S::npos ? lf : lf - start);
                if (lf != S::npos && !line.empty() && line.back() == '\r') line.remove_suffix(1);
                if (line.find('\r') != SV::npos) bad("unexpected CR");
                p.line(trim(line));
                if (lf == S::npos) break;
                start = lf + 1;
            }
        } catch (const std::runtime_error& e) {
            bad(source.file->string() + ':' + std::to_string(line_no) + ": " + e.what());
        }
    }
    return p.finish(source);
}
ConfigSource resolve_source(ConfigSource source) {
    if (source.file) source.file = std::filesystem::absolute(*source.file);
    else {
        const auto candidate = std::filesystem::absolute("config/clock-kiosk-display.conf");
        std::error_code ec;
        const auto status = std::filesystem::symlink_status(candidate, ec);
        if (ec && ec != std::errc::no_such_file_or_directory) throw std::filesystem::filesystem_error("cannot inspect default config", candidate, ec);
        if (status.type() != std::filesystem::file_type::not_found) source.file = candidate;
    }
    return source;
}
}
