#include "OpenMeteoProvider.h"
#include "nlohmann/json.hpp"

#include <curl/curl.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <limits>
#include <locale>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace clockdisplay {
namespace {
using namespace std::chrono;
using Json = nlohmann::json;
namespace fs = std::filesystem;
constexpr std::size_t body_limit = 256 * 1024, cache_limit = 2 * body_limit + 4096;
constexpr auto weather_file = "last-good-weather.json", geo_file = "geocoding.json";
struct Fd {
    const int fd;
    explicit Fd(int value) : fd(value) {}
    ~Fd() { if (fd >= 0) close(fd); }
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
};

fs::path cache_path() {
    const char* xdg = std::getenv("XDG_CACHE_HOME");
    const char* home = std::getenv("HOME");
    fs::path root;
    if (xdg && *xdg && fs::path(xdg).is_absolute()) root = xdg;
    else if (home && fs::path(home).is_absolute()) root = fs::path(home) / ".cache";
    return root.empty() ? root : root / "clock-kiosk-display";
}
bool mkdir_private(const fs::path& dir) {
    if (dir.empty()) return false;
    if (mkdir(dir.c_str(), 0700) == 0 || errno == EEXIST) return true;
    return errno == ENOENT && dir != dir.parent_path() && mkdir_private(dir.parent_path()) &&
           (mkdir(dir.c_str(), 0700) == 0 || errno == EEXIST);
}
bool private_dir(int fd) {
    struct stat info{};
    return fstat(fd, &info) == 0 && S_ISDIR(info.st_mode) && info.st_uid == geteuid() && (info.st_mode & 07777) == 0700;
}
bool private_file(int fd) {
    struct stat info{};
    return fstat(fd, &info) == 0 && S_ISREG(info.st_mode) && info.st_uid == geteuid() &&
           info.st_nlink == 1 && (info.st_mode & 07777) == 0600;
}
Json strict_json(std::string_view text) {
    std::vector<std::set<std::string>> keys;
    return Json::parse(text, [&](int depth, Json::parse_event_t event, Json& item) {
        if (depth > 32) throw std::runtime_error("Open-Meteo JSON depth exceeded");
        if (event == Json::parse_event_t::object_start) keys.emplace_back();
        if (event == Json::parse_event_t::key && !keys.back().insert(item.get<std::string>()).second)
            throw std::runtime_error("duplicate Open-Meteo JSON key");
        if (event == Json::parse_event_t::object_end) keys.pop_back();
        return true;
    });
}
Json read_cache(const fs::path& dir, const char* name) {
    if (dir.empty()) return {};
    const Fd parent(open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    if (!private_dir(parent.fd)) return {};
    const Fd file(openat(parent.fd, name, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC));
    if (!private_file(file.fd)) return {};
    std::string text;
    char buffer[4096];
    for (;;) {
        const auto n = read(file.fd, buffer, sizeof buffer);
        if (n == 0) break;
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 || text.size() + static_cast<std::size_t>(n) > cache_limit) return {};
        text.append(buffer, static_cast<std::size_t>(n));
    }
    return strict_json(text);
}
bool write_cache(const fs::path& dir, const char* name, const Json& value) {
    if (!mkdir_private(dir)) return false;
    const Fd parent(open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    if (!private_dir(parent.fd)) return false;
    const auto text = value.dump();
    if (text.size() > cache_limit) return false;
    // Anchor both temporary creation and publication to the opened directory.
    auto temp = std::string("/proc/self/fd/") + std::to_string(parent.fd) + "/.m4-cache-XXXXXX";
    const Fd file(mkostemp(temp.data(), O_CLOEXEC));
    if (file.fd < 0) return false;
    const auto* leaf = temp.c_str() + temp.find_last_of('/') + 1;
    const auto clean = [&] { unlinkat(parent.fd, leaf, 0); return false; };
    if (fchmod(file.fd, 0600) != 0) return clean();
    std::size_t offset = 0;
    while (offset < text.size()) {
        const auto n = write(file.fd, text.data() + offset, text.size() - offset);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return clean();
        offset += static_cast<std::size_t>(n);
    }
    if (fsync(file.fd) != 0 || renameat(parent.fd, leaf, parent.fd, name) != 0) return clean();
    return fsync(parent.fd) == 0;
}

struct CurlRuntime {
    CurlRuntime() { if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) throw std::runtime_error("curl initialization failed"); }
    ~CurlRuntime() { curl_global_cleanup(); }
};
struct Transfer {
    std::string body;
    const std::atomic<bool>& cancel;
};
std::size_t receive(char* bytes, std::size_t size, std::size_t count, void* context) noexcept {
    auto& t = *static_cast<Transfer*>(context);
    if (t.cancel.load() || (size && count > (body_limit - t.body.size()) / size)) return 0;
    try { t.body.append(bytes, size * count); }
    catch (...) { return 0; }
    return size * count;
}
int progress(void* context, curl_off_t, curl_off_t, curl_off_t, curl_off_t) noexcept {
    return static_cast<Transfer*>(context)->cancel.load() ? 1 : 0;
}
std::string escape(std::string_view input) {
    constexpr char hex[] = "0123456789ABCDEF";
    std::string out;
    for (const unsigned char c : input) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') out += static_cast<char>(c);
        else { out += '%'; out += hex[c >> 4]; out += hex[c & 15]; }
    }
    return out;
}
std::string coordinate(double value) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(15) << value;
    return out.str();
}
std::string normalized(std::string_view text) {
    std::string out;
    bool space = false;
    for (char c : text) {
        if (c == ' ' || c == '\t') { space = !out.empty(); continue; }
        if (space) out += ' ';
        space = false;
        out += c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
    }
    return out;
}
void check_zone(const std::string& zone) {
    if (zone.empty() || zone.size() > 128 || zone.front() == '/' || zone.back() == '/' || zone.find("//") != std::string::npos ||
        zone.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789/_+-") != std::string::npos)
        throw std::runtime_error("invalid Open-Meteo zone");
}
WeatherLocation geo_result(const Json& item) {
    const auto number = [&](const char* key, double limit) {
        const auto& field = item.at(key);
        if (!field.is_number()) throw std::runtime_error("invalid geocoding coordinate");
        const auto n = field.get<double>();
        if (!std::isfinite(n) || std::abs(n) > limit) throw std::runtime_error("invalid geocoding coordinate");
        return n;
    };
    WeatherLocation out{number("latitude", 90), number("longitude", 180), item.at("name").get<std::string>(),
                        item.at("timezone").get<std::string>()};
    if (out.name.empty() || out.name.size() > 192 || std::any_of(out.name.begin(), out.name.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; }))
        throw std::runtime_error("invalid geocoding name");
    check_zone(out.zone);
    return out;
}
WeatherSnapshot forecast(std::string_view body, TemperatureUnit unit, const WeatherLocation& loc) {
    auto out = parse_weather(body, unit);
    check_zone(out.zone);
    if (out.daily.size() != 7 || !out.utc_offset_seconds || (!loc.zone.empty() && loc.zone != out.zone))
        throw std::runtime_error("incomplete Open-Meteo forecast or unexpected zone");
    // Open-Meteo returns grid-cell coordinates. Display and key by the actual
    // requested location, not the potentially shifted response grid centroid.
    out.latitude = loc.latitude;
    out.longitude = loc.longitude;
    out.open_meteo_attribution = true;
    return out;
}
}

struct OpenMeteoProvider::Impl {
    const Config config;
    const Transport transport;
    const fs::path cache = cache_path();
    std::optional<WeatherLocation> selected;
    bool tried_geo = false;
    unsigned failures = 0;
    MonoTime retry = MonoTime::min();
    std::mt19937 rng{std::random_device{}()};

    Impl(Config c, Transport t) : config(std::move(c)), transport(std::move(t)) {
        if (!transport.loopback.empty()) {
            constexpr std::string_view prefix = "http://127.0.0.1:";
            const std::string_view url = transport.loopback;
            if (url.substr(0, prefix.size()) != prefix || url.size() <= prefix.size() ||
                url.substr(prefix.size()).size() > 5 || url.substr(prefix.size()).find_first_not_of("0123456789") != std::string_view::npos ||
                std::stoul(transport.loopback.substr(prefix.size())) > 65535 || std::stoul(transport.loopback.substr(prefix.size())) == 0)
                throw std::runtime_error("test URL must be a numeric IPv4 loopback endpoint with a port");
        }
        if (config.commercial_redistribution) throw std::runtime_error("public Open-Meteo endpoint is disabled for commercial redistribution");
        if (config.latitude && config.longitude)
            selected = WeatherLocation{*config.latitude, *config.longitude, {}, {}};
        else {
            try {
                const auto record = read_cache(cache, geo_file);
                if (record.at("schema") == 1 && record.at("query") == normalized(config.query) && record.at("country_code") == config.country_code) {
                    selected = geo_result(record.at("result"));
                    selected->cached = true;
                }
            } catch (const std::exception&) { /* Optional cache is untrusted. */ }
        }
    }
    MonoTime now() const { return transport.now ? transport.now() : steady_clock::now(); }
    void failed() {
        const auto base = 30u << std::min(failures, 5u);
        failures = std::min(failures + 1u, 6u);
        const double jitter = transport.jitter ? transport.jitter() : std::uniform_real_distribution<double>(-.1, .1)(rng);
        retry = now() + seconds(std::clamp(std::lround(base * (1 + jitter)), 30L, 960L));
    }
    std::string get(bool geo, const std::string& query, const std::atomic<bool>& cancel) const {
        if (cancel.load()) throw std::runtime_error("Open-Meteo request canceled");
        static const CurlRuntime runtime;
        const std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> handle(curl_easy_init(), curl_easy_cleanup);
        if (!handle) throw std::runtime_error("cannot allocate curl handle");
        const auto opt = [&](CURLoption key, auto value) {
            if (curl_easy_setopt(handle.get(), key, value) != CURLE_OK) throw std::runtime_error("cannot configure curl");
        };
        const bool fixture = !transport.loopback.empty();
        const auto base = fixture ? transport.loopback : geo ? "https://geocoding-api.open-meteo.com" : "https://api.open-meteo.com";
        const auto url = base + (geo ? "/v1/search?" : "/v1/forecast?") + query;
        Transfer transfer{{}, cancel};
        opt(CURLOPT_URL, url.c_str());
#if LIBCURL_VERSION_NUM >= 0x075500
        opt(CURLOPT_PROTOCOLS_STR, fixture ? "http" : "https");
#else
        opt(CURLOPT_PROTOCOLS, static_cast<long>(fixture ? CURLPROTO_HTTP : CURLPROTO_HTTPS));
#endif
        opt(CURLOPT_PROXY, "");
        opt(CURLOPT_CONNECTTIMEOUT_MS, transport.connect_ms);
        opt(CURLOPT_TIMEOUT_MS, transport.total_ms);
        opt(CURLOPT_NOSIGNAL, 1L);
        opt(CURLOPT_FOLLOWLOCATION, 0L);
        opt(CURLOPT_SSL_VERIFYPEER, 1L);
        opt(CURLOPT_SSL_VERIFYHOST, 2L);
        opt(CURLOPT_USERAGENT, "clock-kiosk-display/" CLOCK_DISPLAY_VERSION);
        opt(CURLOPT_WRITEFUNCTION, &receive);
        opt(CURLOPT_WRITEDATA, &transfer);
        opt(CURLOPT_XFERINFOFUNCTION, &progress);
        opt(CURLOPT_XFERINFODATA, &transfer);
        opt(CURLOPT_NOPROGRESS, 0L);
        const auto code = curl_easy_perform(handle.get());
        if (code != CURLE_OK) throw std::runtime_error(std::string("Open-Meteo transport: ") + curl_easy_strerror(code));
        long status = 0;
        if (curl_easy_getinfo(handle.get(), CURLINFO_RESPONSE_CODE, &status) != CURLE_OK || status != 200)
            throw std::runtime_error("Open-Meteo HTTP status " + std::to_string(status));
        return transfer.body;
    }
    void resolve(const std::atomic<bool>& cancel) {
        if (config.latitude && config.longitude) return;
        if (!tried_geo) {
            tried_geo = true;
            try {
                auto query = "name=" + escape(config.query) + "&count=1&language=en";
                if (!config.country_code.empty()) query += "&countryCode=" + escape(config.country_code);
                const auto root = strict_json(get(true, query, cancel));
                const auto& rows = root.at("results");
                if (rows.is_array()) {
                    for (const auto& row : rows) {
                        std::optional<WeatherLocation> loc;
                        try { loc = geo_result(row); }
                        catch (const std::exception&) { continue; }
                        if (!config.country_code.empty() && (!row.contains("country_code") || row.at("country_code") != config.country_code)) continue;
                        if (cancel.load()) throw std::runtime_error("geocoding canceled");
                        selected = std::move(loc);
                        try { write_cache(cache, geo_file, {{"schema", 1}, {"query", normalized(config.query)}, {"country_code", config.country_code}, {"result", row}}); }
                        catch (const std::exception&) { /* Cache failure does not discard a valid result. */ }
                        return;
                    }
                }
            } catch (const std::exception&) { /* Offline fallback only for this query/country. */ }
        }
        if (!selected || cancel.load()) throw std::runtime_error("Open-Meteo could not resolve the configured location");
    }
    Snapshot read_seed() const {
        if (!selected) return {};
        try {
            const auto& loc = *selected;
            const auto root = read_cache(cache, weather_file);
            if (root.at("schema") != 1 || root.at("provider") != "open_meteo" ||
                root.at("latitude") != loc.latitude || root.at("longitude") != loc.longitude) return {};
            const auto wall_seconds = floor<seconds>(system_clock::now()).time_since_epoch();
            const auto& time = root.at("fetched_unix_seconds");
            if (!time.is_number_integer() || time < 946684800 || time > wall_seconds.count()) return {};
            const auto fetched = seconds(time.get<long long>());
            auto body = root.at("payload").get<std::string>();
            if (body.size() > body_limit) return {};
            auto snapshot = forecast(body, config.temperature_unit, loc);
            if (root.at("zone") != snapshot.zone) return {};
            snapshot.fetched_wall = WallTime(fetched);
            snapshot.fetched_mono = now();
            snapshot.age_at_seed = wall_seconds - fetched;
            snapshot.from_cache = true;
            return std::make_shared<const WeatherSnapshot>(std::move(snapshot));
        } catch (const std::exception&) { return {}; }
    }
    Snapshot acquire(const std::atomic<bool>& cancel) {
        if (cancel.load() || now() < retry) return {};
        try {
            resolve(cancel);
            const auto& loc = *selected;
            const auto query = "latitude=" + coordinate(loc.latitude) + "&longitude=" + coordinate(loc.longitude) +
                "&forecast_days=7&current=temperature_2m,weather_code,is_day,wind_speed_10m"
                "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max&timezone=auto" +
                (config.temperature_unit == TemperatureUnit::Celsius ? std::string("&temperature_unit=celsius&wind_speed_unit=kmh") : "&temperature_unit=fahrenheit&wind_speed_unit=mph");
            const auto body = get(false, query, cancel);
            auto snapshot = forecast(body, config.temperature_unit, loc);
            if (cancel.load()) return {};
            snapshot.fetched_wall = system_clock::now();
            snapshot.fetched_mono = now();
            try {
                write_cache(cache, weather_file, {{"schema", 1}, {"provider", "open_meteo"}, {"latitude", loc.latitude},
                    {"longitude", loc.longitude}, {"zone", snapshot.zone}, {"fetched_unix_seconds", floor<seconds>(snapshot.fetched_wall).time_since_epoch().count()}, {"payload", body}});
            } catch (const std::exception&) { /* Live data remains usable. */ }
            retry = MonoTime::min();
            failures = 0;
            return std::make_shared<const WeatherSnapshot>(std::move(snapshot));
        } catch (const std::exception&) {
            if (!cancel.load()) failed();
            throw;
        }
    }
};
OpenMeteoProvider::OpenMeteoProvider(Config config) : OpenMeteoProvider(std::move(config), {}) {}
OpenMeteoProvider::OpenMeteoProvider(Config config, Transport t) : impl_(std::make_unique<Impl>(std::move(config), std::move(t))) {}
OpenMeteoProvider::~OpenMeteoProvider() = default;
Snapshot OpenMeteoProvider::seed() const { return impl_->read_seed(); }
Snapshot OpenMeteoProvider::prepare_reload(const std::atomic<bool>& cancel) const { impl_->resolve(cancel); return seed(); }
Snapshot OpenMeteoProvider::fetch() const { const std::atomic<bool> cancel{false}; return fetch(cancel); }
Snapshot OpenMeteoProvider::fetch(const std::atomic<bool>& cancel) const { return impl_->acquire(cancel); }
std::optional<WeatherLocation> OpenMeteoProvider::location() const { return impl_->selected; }
MonoTime OpenMeteoProvider::retry_at() const { return impl_->retry; }
std::shared_ptr<const IWeatherProvider> make_live_provider(const Config& c) {
    if (c.provider == "open_meteo") return std::make_shared<OpenMeteoProvider>(c);
    return make_provider(c);
}
}
