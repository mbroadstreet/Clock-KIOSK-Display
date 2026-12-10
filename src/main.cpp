#include "SdlShell.h"
#include "OpenMeteoProvider.h"

#include <charconv>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace {
using namespace clockdisplay;
using namespace std::chrono;
enum class Mode { Live, Version, Validate, Png };
struct Options {
    Mode mode = Mode::Live;
    ConfigSource config;
    std::optional<std::filesystem::path> png;
    std::optional<std::string> render_time;
    bool overlay = false;
};
[[noreturn]] void bad(const std::string& reason) { throw std::runtime_error(reason); }
Options parse(int argc, char* argv[]) {
    Options o;
    const auto mode = [&](Mode next) {
        if (o.mode != Mode::Live) bad("conflicting or repeated commands");
        o.mode = next;
    };
    for (int i = 1; i < argc; ++i) {
        const std::string flag = argv[i];
        const auto arg = [&]() -> std::string {
            if (i + 1 >= argc || !*argv[i + 1] || std::string_view(argv[i + 1]).substr(0, 2) == "--") bad("missing value for " + flag);
            return argv[++i];
        };
        const auto once = [&](bool seen) { if (seen) bad("repeated or conflicting option: " + flag); };
        if (flag == "--version") mode(Mode::Version);
        else if (flag == "--validate-config") mode(Mode::Validate);
        else if (flag == "--render-png") { mode(Mode::Png); o.png = arg(); }
        else if (flag == "--render-time") { once(o.render_time.has_value()); o.render_time = arg(); }
        else if (flag == "--render-overlay") { once(o.overlay); o.overlay = true; }
        else if (flag == "--config") { once(o.config.file.has_value()); o.config.file = arg(); }
        else if (flag == "--preset") { once(o.config.cli_preset.has_value()); o.config.cli_preset = arg(); }
        else if (flag == "--fullscreen" || flag == "--windowed") { once(o.config.cli_fullscreen.has_value()); o.config.cli_fullscreen = flag == "--fullscreen"; }
        else bad("unknown option: " + flag);
    }
    if (o.mode == Mode::Version && argc != 2) bad("--version takes no other options");
    if ((o.render_time || o.overlay) && o.mode != Mode::Png) bad("--render-time and --render-overlay require --render-png");
    return o;
}
WallTime checked_seconds(long long value) {
    if (value < ceil<seconds>(WallTime::min()).time_since_epoch().count() ||
        value > floor<seconds>(WallTime::max()).time_since_epoch().count()) bad("render time out of range");
    return WallTime(seconds(value));
}
WallTime parse_time(const std::string& s) {
    long long epoch = 0;
    const auto number = std::from_chars(s.data(), s.data() + s.size(), epoch);
    if (number.ec == std::errc{} && number.ptr == s.data() + s.size()) return checked_seconds(epoch);
    auto t = parse_civil_time(s);
    const auto desired = t;
    // mktime normalizes DST gaps; do not silently accept a different local label.
    const auto out = checked_seconds(std::mktime(&t));
    const auto l = local_sample(out, {}).local;
    if (l.tm_year != desired.tm_year || l.tm_mon != desired.tm_mon || l.tm_mday != desired.tm_mday ||
        l.tm_hour != desired.tm_hour || l.tm_min != desired.tm_min || l.tm_sec != desired.tm_sec)
        bad("render time is not a representable local civil time (possibly a DST gap)");
    return out;
}
class FixedClock final : public IClock {
public:
    explicit FixedClock(ClockSample fixed) : fixed_(fixed) {}
    ClockSample sample() const override { return fixed_; }
private:
    ClockSample fixed_;
};
void write_png(const std::filesystem::path& path, Rect v, const Config& cfg, const DisplayState& state, const ClockView& view) {
    std::unique_ptr<cairo_surface_t, decltype(&cairo_surface_destroy)> image(
        cairo_image_surface_create(CAIRO_FORMAT_ARGB32, v.w, v.h), cairo_surface_destroy);
    std::unique_ptr<cairo_t, decltype(&cairo_destroy)> cr(cairo_create(image.get()), cairo_destroy);
    view.render(cr.get(), v, state, cfg);
    const auto draw = cairo_status(cr.get());
    if (draw != CAIRO_STATUS_SUCCESS) bad(cairo_status_to_string(draw));
    const auto status = cairo_surface_write_to_png(image.get(), path.c_str());
    if (status != CAIRO_STATUS_SUCCESS) bad(path.string() + ": " + cairo_status_to_string(status));
}
}

int main(int argc, char* argv[]) {
    try {
        auto options = parse(argc, argv);
        if (options.mode == Mode::Version) {
            std::cout << "clock-kiosk-display " << CLOCK_DISPLAY_VERSION << '\n';
            return 0;
        }
        auto source = resolve_source(std::move(options.config));
        auto presets = load_config(source);
        auto config = presets.select(presets.initial);
        const Rect v{0, 0, config.width, config.height};
        auto fonts = prepare_fonts(config, v);
        const auto provider = make_live_provider(config);
        auto snapshot = provider ? provider->seed() : Snapshot{};
        auto location = provider ? provider->location() : std::nullopt;
        if (options.mode == Mode::Validate) return 0;

        ClockView view(std::move(fonts));
        if (options.mode == Mode::Png) {
            const auto wall = options.render_time ? parse_time(*options.render_time) : system_clock::now();
            const FixedClock clock(local_sample(wall, snapshot ? snapshot->fetched_mono : steady_clock::now()));
            ClockWeatherEngine engine(clock, config, std::move(snapshot), std::move(location));
            if (options.overlay) engine.toggle_overlay();
            write_png(*options.png, v, config, engine.state(), view);
            return 0;
        }
        const SystemClock clock;
        ClockWeatherEngine engine(clock, std::move(config), std::move(snapshot), std::move(location));
        return run_sdl(source, std::move(presets), engine, view, provider, {}, make_live_provider);
    } catch (const std::exception& e) {
        std::cerr << "clock-kiosk-display: " << e.what() << '\n';
        return 1;
    }
}
