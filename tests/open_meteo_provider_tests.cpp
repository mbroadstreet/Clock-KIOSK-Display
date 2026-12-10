#include "OpenMeteoProvider.h"
#include "Test.h"
#include "nlohmann/json.hpp"

#include <arpa/inet.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace clockdisplay {
struct OpenMeteoTestAccess {
    static OpenMeteoProvider provider(Config cfg, const std::string& url, const MonoTime* mono = nullptr,
                                     long connect_ms = 500, long total_ms = 3000, double jitter = 0) {
        OpenMeteoProvider::Transport transport{url, connect_ms, total_ms, {}, [=] { return jitter; }};
        if (mono) transport.now = [mono] { return *mono; };
        return OpenMeteoProvider(std::move(cfg), std::move(transport));
    }
};
}
namespace {
using namespace test;
using nlohmann::json;
namespace fs = std::filesystem;
std::string good;
struct Socket {
    int fd;
    explicit Socket(int value) : fd(value) { CHECK(fd >= 0); }
    ~Socket() { close(fd); }
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
};
class Listener {
public:
    explicit Listener(int backlog) : socket(::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0)) {
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        CHECK(bind(socket.fd, reinterpret_cast<const sockaddr*>(&addr), sizeof addr) == 0);
        socklen_t len = sizeof addr;
        CHECK(getsockname(socket.fd, reinterpret_cast<sockaddr*>(&addr), &len) == 0);
        CHECK(listen(socket.fd, backlog) == 0);
    }
    std::string url() const { return "http://127.0.0.1:" + std::to_string(ntohs(addr.sin_port)); }
    int connect(int fd) const { return ::connect(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof addr); }
    Socket socket;
    sockaddr_in addr{};
};
struct Response { int status; std::string body; bool stall = false; };
class Server {
public:
    explicit Server(std::vector<Response> plan) : plan_(std::move(plan)), runner_(&Server::serve, this) {}
    ~Server() {
        { std::lock_guard<std::mutex> lock(m_); stop_ = true; }
        cv_.notify_all();
        runner_.join();
    }
    std::string url() const { return listen_.url(); }
    std::vector<std::string> requests() {
        std::lock_guard<std::mutex> lock(m_);
        return seen_;
    }
    bool wait_for_request() {
        std::unique_lock<std::mutex> lock(m_);
        return cv_.wait_for(lock, seconds(2), [&] { return !seen_.empty(); });
    }
private:
    void serve() {
        for (const auto& reply : plan_) {
            pollfd incoming{listen_.socket.fd, POLLIN, 0};
            while (poll(&incoming, 1, 20) == 0) {
                std::lock_guard<std::mutex> lock(m_);
                if (stop_) return;
            }
            const int fd = accept4(listen_.socket.fd, nullptr, nullptr, SOCK_CLOEXEC);
            if (fd < 0) return;
            Socket client(fd);
            const timeval limit{2, 0};
            setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit);
            setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof limit);
            std::string line;
            char buffer[2048];
            while (line.find("\r\n\r\n") == std::string::npos && line.size() < 8192) {
                const auto n = recv(fd, buffer, sizeof buffer, 0);
                if (n <= 0) return;
                line.append(buffer, static_cast<std::size_t>(n));
            }
            {
                std::unique_lock<std::mutex> lock(m_);
                seen_.push_back(std::move(line));
                cv_.notify_all();
                if (reply.stall) { cv_.wait(lock, [&] { return stop_; }); return; }
            }
            const auto response = "HTTP/1.1 " + std::to_string(reply.status) + " Result\r\nContent-Length: " +
                std::to_string(reply.body.size()) + "\r\nConnection: close\r\n\r\n" + reply.body;
            std::size_t sent = 0;
            while (sent < response.size()) {
                const auto n = send(fd, response.data() + sent, response.size() - sent, MSG_NOSIGNAL);
                if (n <= 0) break;
                sent += static_cast<std::size_t>(n);
            }
        }
    }
    Listener listen_{8};
    std::vector<Response> plan_;
    std::mutex m_;
    std::condition_variable cv_;
    std::vector<std::string> seen_;
    bool stop_ = false;
    std::thread runner_;
};
Config live() { Config c; c.provider = "open_meteo"; return c; }
void cache_in(const Workspace& w) { CHECK(setenv("XDG_CACHE_HOME", w.dir.c_str(), 1) == 0); }
void good_and_backoff() {
    Workspace w;
    cache_in(w);
    Server server({{500, ""}, {429, ""}, {500, ""}, {429, ""}, {500, ""}, {429, ""}, {500, ""}, {200, good}, {500, ""}});
    MonoTime now{};
    auto p = OpenMeteoTestAccess::provider(live(), server.url(), &now);
    CHECK(!p.seed() && server.requests().empty());
    for (const auto delay : {30, 60, 120, 240, 480, 960, 960}) {
        rejects([&] { p.fetch(); }, "Open-Meteo HTTP status");
        CHECK(p.retry_at() == now + seconds(delay));
        const auto count = server.requests().size();
        now = p.retry_at() - seconds(1);
        CHECK(!p.fetch() && server.requests().size() == count);
        now = p.retry_at();
    }
    const auto snapshot = p.fetch();
    CHECK(snapshot && snapshot->daily.size() == 7 && snapshot->open_meteo_attribution && !snapshot->from_cache);
    CHECK(snapshot->latitude == *live().latitude && snapshot->longitude == *live().longitude);
    CHECK(snapshot->temperature == 37 && snapshot->wind == 5 && !snapshot->is_day);
    CHECK(p.retry_at() == MonoTime::min());
    rejects([&] { p.fetch(); }, "HTTP status 500");
    CHECK(p.retry_at() == now + seconds(30));
    const auto request = server.requests().front();
    for (const auto* token : {"GET /v1/forecast?", "forecast_days=7", "current=temperature_2m,weather_code,is_day,wind_speed_10m",
        "daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max", "timezone=auto",
        "temperature_unit=fahrenheit&wind_speed_unit=mph", "User-Agent: clock-kiosk-display/"}) CHECK(request.find(token) != std::string::npos);
    Server jitter_server({{500, ""}, {429, ""}});
    auto variant = OpenMeteoTestAccess::provider(live(), jitter_server.url(), &now, 500, 3000, .1);
    rejects([&] { variant.fetch(); }, "status 500");
    CHECK(variant.retry_at() == now + seconds(33));
    now = variant.retry_at();
    rejects([&] { variant.fetch(); }, "status 429");
    CHECK(variant.retry_at() == now + seconds(66));
}
void wind_unit_aliases() {
    Workspace w;
    cache_in(w);
    auto body = json::parse(good);
    body["current_units"]["wind_speed_10m"] = "mp/h";
    const auto imperial = body.dump();
    body["current_units"]["wind_speed_10m"] = "km/h";
    const auto metric = body.dump();
    body["current_units"]["wind_speed_10m"] = "kmh";
    Server server({{200, imperial}, {200, metric}, {200, body.dump()}});
    auto p = OpenMeteoTestAccess::provider(live(), server.url());
    CHECK(p.fetch()->wind == 5);
    CHECK(p.seed()->wind == 5);
    auto c = live();
    c.temperature_unit = TemperatureUnit::Celsius;
    auto m = OpenMeteoTestAccess::provider(c, server.url());
    CHECK(m.fetch()->wind == 5);
    CHECK(m.fetch()->wind == 5);
    CHECK(m.seed()->wind == 5);
    CHECK(server.requests().size() == 3);
}
void bad_responses() {
    Workspace w;
    cache_in(w);
    auto incomplete = json::parse(good);
    incomplete["daily"].erase("temperature_2m_min");
    Server server({{302, good}, {200, std::string(256 * 1024 + 1, 'X')}, {200, "{"}, {200, incomplete.dump()}});
    for (const auto* reason : {"HTTP status 302", "writing", "parse error", "temperature_2m_min"}) {
        auto p = OpenMeteoTestAccess::provider(live(), server.url());
        rejects([&] { p.fetch(); }, reason);
        CHECK(!p.seed());
    }
    CHECK(server.requests().size() == 4 && !fs::exists(w.dir / "clock-kiosk-display"));
}
void timeouts_and_cancel() {
    Workspace w;
    cache_in(w);
    // A bound loopback listener with a full accept queue stalls TCP connect
    // without routing to a black-holed address outside this machine.
    Listener queue(0);
    Socket occupying(socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0));
    CHECK(queue.connect(occupying.fd) == 0);
    Socket pending(socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0));
    CHECK(queue.connect(pending.fd) < 0 && errno == EINPROGRESS);
    pollfd waiting{pending.fd, POLLOUT, 0};
    CHECK(poll(&waiting, 1, 75) == 0);
    auto connect = OpenMeteoTestAccess::provider(live(), queue.url(), nullptr, 160, 2000);
    auto started = steady_clock::now();
    rejects([&] { connect.fetch(); }, "Timeout");
    CHECK(steady_clock::now() - started >= milliseconds(120) && steady_clock::now() - started < milliseconds(1300));

    Server silent({{200, "", true}});
    auto total = OpenMeteoTestAccess::provider(live(), silent.url(), nullptr, 100, 420);
    started = steady_clock::now();
    rejects([&] { total.fetch(); }, "Timeout");
    CHECK(silent.requests().size() == 1 && steady_clock::now() - started >= milliseconds(340) && steady_clock::now() - started < seconds(2));

    Server active({{200, "", true}});
    auto canceled = OpenMeteoTestAccess::provider(live(), active.url(), nullptr, 500, 5000);
    std::atomic<bool> cancel{false};
    std::string error;
    std::thread client([&] {
        try { canceled.fetch(cancel); }
        catch (const std::exception& e) { error = e.what(); }
    });
    const bool entered = active.wait_for_request();
    started = steady_clock::now();
    cancel.store(true);
    client.join();
    CHECK(entered && error.find("callback") != std::string::npos && steady_clock::now() - started < seconds(3));
    CHECK(canceled.retry_at() == MonoTime::min());
}
ino_t mode(const fs::path& path, mode_t expected, bool regular) {
    struct stat info{};
    CHECK(lstat(path.c_str(), &info) == 0 && (info.st_mode & 07777) == expected && info.st_uid == geteuid());
    if (regular) CHECK(S_ISREG(info.st_mode) && info.st_nlink == 1);
    else CHECK(S_ISDIR(info.st_mode));
    return info.st_ino;
}
void geo_and_cache() {
    Workspace w;
    cache_in(w);
    auto c = live();
    c.query_mode = true;
    c.latitude.reset(); c.longitude.reset();
    c.query = "Spokane & Valley";
    c.country_code = "US";
    const std::string geocoding = R"({"results":[{"latitude":95},{"latitude":47.62,"longitude":-117.25,"timezone":"America/Los_Angeles","name":"Spokane Valley","country_code":"US"}]})";
    Server server({{200, geocoding}, {200, good}, {200, good}, {500, ""}, {200, good}});
    const auto dir = w.dir / "clock-kiosk-display";
    const auto lkg = dir / "last-good-weather.json", geo = dir / "geocoding.json";
    MonoTime now{};
    auto p = OpenMeteoTestAccess::provider(c, server.url(), &now);
    CHECK(!p.location());
    CHECK(p.fetch());
    CHECK(p.location()->name == "Spokane Valley" && !p.location()->cached);
    CHECK(server.requests().at(0).find("GET /v1/search?name=Spokane%20%26%20Valley&count=1&language=en&countryCode=US") != std::string::npos);
    const auto request = server.requests().at(1);
    const std::string prefix = "GET /v1/forecast?latitude=";
    CHECK(request.find(prefix) == 0 && std::stod(request.substr(prefix.size())) == 47.62);
    mode(dir, 0700, false);
    mode(geo, 0600, true);
    const auto inode = mode(lkg, 0600, true);
    CHECK(p.fetch() && mode(lkg, 0600, true) != inode); // same-directory atomic replacement, not truncation
    CHECK(std::distance(fs::directory_iterator(dir), fs::directory_iterator{}) == 2);
    json cache;
    { std::ifstream in(lkg); in >> cache; }
    const auto fetched = cache.at("fetched_unix_seconds").get<long long>();
    cache["fetched_unix_seconds"] = fetched - 4500;
    { std::ofstream of(lkg); of << cache; }
    auto cold = OpenMeteoTestAccess::provider(c, server.url(), &now);
    CHECK(cold.location()->cached);
    const auto seed = cold.seed();
    CHECK(seed && seed->from_cache && seed->open_meteo_attribution && seed->age_at_seed >= seconds(4500));
    CHECK(server.requests().size() == 3);
    const std::atomic<bool> cancel{false};
    CHECK(cold.prepare_reload(cancel) && cold.location()->cached);
    CHECK(cold.fetch() && server.requests().size() == 5);

    FakeClock clock;
    clock.mono = now;
    ClockWeatherEngine engine(clock, c, seed, cold.location());
    CHECK(engine.state().freshness == Freshness::Stale);
    clock.advance(seconds(c.expire_seconds));
    clock.wall -= hours(24);
    engine.tick();
    CHECK(engine.state().freshness == Freshness::Expired && engine.state().age > seed->age_at_seed);
    auto younger_copy = std::make_shared<WeatherSnapshot>(*seed);
    younger_copy->age_at_seed = seconds(0); younger_copy->fetched_mono = clock.mono;
    CHECK(engine.reload([&] { return ReloadCandidate{c, younger_copy, cold.location()}; }));
    CHECK(engine.state().freshness == Freshness::Expired);

    auto another_query = c;
    another_query.country_code = "CA";
    auto mismatch = OpenMeteoTestAccess::provider(another_query, server.url(), &now);
    CHECK(!mismatch.location() && !mismatch.seed());
    c.latitude = 42; c.longitude = -120;
    c.temperature_unit = TemperatureUnit::Celsius;
    Server override_server({{200, good}});
    auto hard = OpenMeteoTestAccess::provider(c, override_server.url(), &now);
    CHECK(!hard.seed() && hard.location()->latitude == 42);
    const auto metric = hard.fetch();
    CHECK(metric && metric->units == TemperatureUnit::Celsius && metric->wind == 5 * 1.609344);
    CHECK(override_server.requests().size() == 1 && override_server.requests().at(0).find("temperature_unit=celsius&wind_speed_unit=kmh") != std::string::npos);
    CHECK(!cold.seed()); // same cache directory, no mixing after coordinate override
}
void fallback_and_future_stamp() {
    Workspace w;
    CHECK(unsetenv("XDG_CACHE_HOME") == 0);
    CHECK(setenv("HOME", w.dir.c_str(), 1) == 0);
    Server server({{200, good}});
    auto p = OpenMeteoTestAccess::provider(live(), server.url());
    CHECK(p.fetch() && p.seed());
    const auto dir = w.dir / ".cache" / "clock-kiosk-display";
    mode(dir, 0700, false);
    const auto path = dir / "last-good-weather.json";
    json record;
    { std::ifstream in(path); in >> record; }
    record["fetched_unix_seconds"] = floor<seconds>(system_clock::now()).time_since_epoch().count() + 3600;
    { std::ofstream out(path); out << record; }
    CHECK(!p.seed());
    rejects([&] { OpenMeteoTestAccess::provider(live(), "http://127.0.0.1:80@outside.invalid"); }, "loopback");
}
}
int main(int argc, char** argv) {
    if (argc != 2) return 2;
    std::ifstream input(argv[1]);
    good.assign(std::istreambuf_iterator<char>(input), {});
    if (good.empty()) return 2;
    return run({{"seven-day forecast, attribution, 500/429, capped jittered backoff and reset", good_and_backoff},
                {"live and LKG wind label aliases", wind_unit_aliases},
                {"redirect, oversized body, malformed and incomplete JSON", bad_responses},
                {"isolated TCP connect timeout, total timeout and shutdown cancellation", timeouts_and_cancel},
                {"geocoding, atomic private cache, cold age, scope, explicit override", geo_and_cache},
                {"HOME cache fallback, future timestamp and loopback guard", fallback_and_future_stamp}});
}
