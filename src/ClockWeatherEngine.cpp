#include "ClockWeatherEngine.h"
#include "Strings.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace clockdisplay {
using namespace std::chrono;
ClockSample local_sample(WallTime wall, MonoTime mono) {
    const auto second = floor<seconds>(wall);
    const auto t = system_clock::to_time_t(second);
    const auto* local = std::localtime(&t); // called on the engine/shell thread only
    if (!local) throw std::runtime_error("wall time cannot be represented as local time");
    const auto l = *local;
    const long long civil = days_since_epoch({l.tm_year + 1900, l.tm_mon + 1, l.tm_mday}) * 86400 +
                            l.tm_hour * 3600 + l.tm_min * 60 + l.tm_sec;
    return {wall, mono, l, static_cast<int>(civil - second.time_since_epoch().count())};
}
ClockSample SystemClock::sample() const { return local_sample(system_clock::now(), steady_clock::now()); }
int lunar_slot(WallTime utc) {
    constexpr double period_seconds = 29.53058867 * 86400;
    const auto epoch_seconds = days_since_epoch({2000, 1, 6}) * 86400 + 18 * 3600 + 14 * 60;
    const auto elapsed = duration<double>(utc.time_since_epoch()).count() - static_cast<double>(epoch_seconds);
    const auto remainder = std::fmod(elapsed, period_seconds);
    const auto nearest = static_cast<int>(std::lround(remainder * 28 / period_seconds));
    return (nearest + 28) % 28;
}
ClockWeatherEngine::ClockWeatherEngine(const IClock& clock, Config config, Snapshot initial, std::optional<WeatherLocation> location)
    : clock_(clock), cfg_(std::move(config)) {
    state_.compact = !cfg_.visual.show_icons;
    state_.reload_status = en::not_reloaded;
    state_.weather = std::move(initial);
    state_.location = std::move(location);
    tick();
}
void ClockWeatherEngine::mark(DirtyRegion flag) {
    if (dirty_ == DirtyRegion::Full || flag == DirtyRegion::Full) { dirty_ = DirtyRegion::Full; return; }
    dirty_ = static_cast<DirtyRegion>(static_cast<unsigned>(dirty_) | static_cast<unsigned>(flag));
}
DirtyRegion ClockWeatherEngine::take_dirty() { return std::exchange(dirty_, DirtyRegion::None); }
void ClockWeatherEngine::tick() {
    const auto now = clock_.sample();
    const auto jump = sampled_ && (abs((now.wall - previous_.wall) - (now.mono - previous_.mono)) > seconds(2) ||
                                   now.utc_offset_seconds != previous_.utc_offset_seconds);
    previous_ = now;
    sampled_ = true;
    auto time = en::time(now.local, cfg_.visual);
    auto date = en::date(now.local, cfg_.visual);
    if (jump || date != state_.date) mark(DirtyRegion::Full);
    else if (time != state_.time) mark(DirtyRegion::TimeOnly);
    state_.time = std::move(time);
    state_.date = std::move(date);
    const auto moon = lunar_slot(now.wall);
    if (moon != state_.moon && !state_.compact && cfg_.visual.show_moon_phase) mark(DirtyRegion::Icons);
    state_.moon = moon;
    if (toast_until_ && now.mono >= *toast_until_) {
        state_.toast.clear(); toast_until_.reset(); mark(DirtyRegion::Toast);
    }
    const auto age = state_.weather ? state_.weather->age_at_seed + std::max(seconds(0), duration_cast<seconds>(now.mono - state_.weather->fetched_mono)) : seconds(0);
    const auto freshness = !state_.weather ? Freshness::Unavailable : age >= seconds(cfg_.expire_seconds) ? Freshness::Expired :
                           age >= seconds(cfg_.stale_seconds) ? Freshness::Stale : Freshness::Fresh;
    if (freshness != state_.freshness) {
        // Entering Stale keeps all weather values and glyphs. Only the place
        // column moves to accommodate its badge; expiry also hides data.
        mark(state_.freshness == Freshness::Fresh && freshness == Freshness::Stale ? DirtyRegion::Location : DirtyRegion::Weather);
    }
    if (state_.overlay && (freshness != state_.freshness || duration_cast<minutes>(age) != duration_cast<minutes>(state_.age))) mark(DirtyRegion::Overlay);
    state_.freshness = freshness;
    state_.age = age;
}
int ClockWeatherEngine::next_wakeup_ms() const {
    const auto now = clock_.sample();
    const auto mode = cfg_.visual.show_seconds ? seconds(1) : seconds(60);
    // Same local-second phase as the WallTime, even for zones with sub-minute historical offsets.
    const auto shifted = now.wall + seconds(now.utc_offset_seconds);
    const auto cell = [&](WallTime t) { return floor<seconds>(t) - seconds((floor<seconds>(t).time_since_epoch().count() % mode.count() + mode.count()) % mode.count()); };
    auto wait = cell(shifted) + mode - shifted;
    if (cell(shifted) != cell(previous_.wall + seconds(previous_.utc_offset_seconds)) ||
        now.utc_offset_seconds != previous_.utc_offset_seconds || abs((now.wall - previous_.wall) - (now.mono - previous_.mono)) > seconds(2))
        return 1;
    const auto limit = [&](MonoTime deadline) { wait = std::min(wait, duration_cast<WallTime::duration>(deadline - now.mono)); };
    if (toast_until_) limit(*toast_until_);
    if (state_.weather && state_.freshness != Freshness::Expired) {
        const auto threshold = state_.freshness == Freshness::Fresh ? cfg_.stale_seconds : cfg_.expire_seconds;
        limit(state_.weather->fetched_mono + (seconds(threshold) - state_.weather->age_at_seed));
    }
    if (state_.weather && state_.overlay) limit(state_.weather->fetched_mono + (duration_cast<minutes>(state_.age) + minutes(1) - state_.weather->age_at_seed));
    return static_cast<int>(std::clamp(ceil<milliseconds>(wait).count(), milliseconds::rep{1}, static_cast<milliseconds::rep>(std::numeric_limits<int>::max())));
}
void ClockWeatherEngine::toggle_compact() { state_.compact = !state_.compact; invalidate(); }
void ClockWeatherEngine::toggle_overlay() { state_.overlay = !state_.overlay; invalidate(); }
void ClockWeatherEngine::post_toast(std::string_view text) {
    const auto until = clock_.sample().mono + seconds(cfg_.visual.toast_seconds);
    if (state_.toast != text) mark(DirtyRegion::Toast);
    state_.toast = text;
    toast_until_ = until;
}
bool ClockWeatherEngine::request_weather() {
    if (cfg_.provider == "file" && !cfg_.weather_file) { post_toast(en::no_file); return false; }
    const auto now = clock_.sample().mono;
    if (last_manual_ && now - *last_manual_ < seconds(cfg_.refresh_cooldown_seconds)) { post_toast(en::cooldown); return false; }
    last_manual_ = now;
    post_toast(en::refreshing);
    return true;
}
namespace {
bool matches(const Snapshot& weather, const WeatherLocation& location) {
    return weather && weather->latitude == location.latitude && weather->longitude == location.longitude &&
           (location.zone.empty() || weather->zone == location.zone);
}
}
void ClockWeatherEngine::weather_result(std::uint64_t generation, Snapshot snapshot, std::optional<WeatherLocation> location) {
    if (generation != generation_) return;
    if (location) {
        if (state_.weather && !matches(state_.weather, *location)) state_.weather.reset();
        state_.location = std::move(location);
        invalidate();
    }
    if (!snapshot) { post_toast(en::refresh_failed); tick(); return; }
    state_.weather = std::move(snapshot);
    tick();
    invalidate();
}
bool ClockWeatherEngine::cycle_preset(const ConfigSet& presets, const std::function<void(const Config&)>& prepare) {
    if (presets.order.size() < 2) return false;
    try {
        auto it = std::find(presets.order.begin(), presets.order.end(), cfg_.preset);
        if (it == presets.order.end() || ++it == presets.order.end()) it = presets.order.begin();
        auto candidate = presets.select(*it);
        prepare(candidate);
        cfg_ = std::move(candidate);
        state_.compact = !cfg_.visual.show_icons;
        tick(); invalidate();
        return true;
    } catch (const std::exception& e) {
        post_toast(std::string(en::preset_failed) + ": " + e.what());
        return false;
    }
}
bool ClockWeatherEngine::reload(const std::function<ReloadCandidate()>& prepare) {
    ReloadCandidate candidate;
    try { candidate = prepare(); }
    catch (const std::exception& e) {
        state_.reload_status = std::string(en::reload_failed) + ": " + e.what();
        post_toast(state_.reload_status);
        if (state_.overlay) mark(DirtyRegion::Overlay);
        return false;
    }
    const bool deferred = candidate.config.width != cfg_.width || candidate.config.height != cfg_.height ||
                          candidate.config.fullscreen != cfg_.fullscreen;
    if (candidate.config.provider == "open_meteo" && cfg_.provider == candidate.config.provider &&
        candidate.config.temperature_unit == cfg_.temperature_unit && candidate.location && matches(state_.weather, *candidate.location) &&
        (!candidate.snapshot || (candidate.snapshot->zone == state_.weather->zone &&
          candidate.snapshot->fetched_wall <= floor<seconds>(state_.weather->fetched_wall))))
        candidate.snapshot = state_.weather; // Never re-age the same sample against a corrected wall clock.
    cfg_ = std::move(candidate.config);
    state_.weather = std::move(candidate.snapshot);
    state_.location = std::move(candidate.location);
    ++generation_;
    state_.compact = !cfg_.visual.show_icons;
    state_.reload_status = deferred ? en::deferred : en::reloaded;
    post_toast(state_.reload_status);
    tick(); invalidate();
    return true;
}
}
