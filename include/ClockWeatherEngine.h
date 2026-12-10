#pragma once

#include "WeatherModel.h"
#include <cstdint>
#include <functional>

namespace clockdisplay {
struct ClockSample { WallTime wall; MonoTime mono; std::tm local; int utc_offset_seconds; };
class IClock {
public:
    virtual ~IClock() = default;
    virtual ClockSample sample() const = 0;
};
ClockSample local_sample(WallTime wall, MonoTime mono);
class SystemClock final : public IClock { public: ClockSample sample() const override; };

enum class Freshness { Fresh, Stale, Expired, Unavailable };
enum class DirtyRegion : unsigned {
    None = 0, TimeOnly = 1, Toast = 2, Weather = 4, Overlay = 8, Full = 16, Location = 32, Icons = 64
};
constexpr bool has(DirtyRegion all, DirtyRegion part) { return (static_cast<unsigned>(all) & static_cast<unsigned>(part)) != 0; }
struct DisplayState {
    std::string time, date, toast, reload_status;
    Snapshot weather;
    std::optional<WeatherLocation> location;
    Freshness freshness = Freshness::Unavailable;
    std::chrono::seconds age{0};
    int moon = 0;
    bool compact = false, overlay = false;
};
struct ReloadCandidate { Config config; Snapshot snapshot; std::optional<WeatherLocation> location = {}; };
int lunar_slot(WallTime utc);
class ClockWeatherEngine {
public:
    ClockWeatherEngine(const IClock& clock, Config config, Snapshot initial = {}, std::optional<WeatherLocation> location = {});
    const DisplayState& state() const { return state_; }
    const Config& config() const { return cfg_; }
    std::uint64_t generation() const { return generation_; }
    void tick();
    int next_wakeup_ms() const;
    DirtyRegion take_dirty();
    void invalidate() { dirty_ = DirtyRegion::Full; }
    void toggle_compact();
    void toggle_overlay();
    void post_toast(std::string_view text);
    bool request_weather();
    void weather_result(std::uint64_t generation, Snapshot snapshot, std::optional<WeatherLocation> location = {});
    bool cycle_preset(const ConfigSet& configs, const std::function<void(const Config&)>& prepare);
    bool reload(const std::function<ReloadCandidate()>& prepare);
private:
    void mark(DirtyRegion flag);
    const IClock& clock_;
    Config cfg_;
    DisplayState state_;
    ClockSample previous_{};
    bool sampled_ = false;
    DirtyRegion dirty_ = DirtyRegion::Full;
    std::optional<MonoTime> toast_until_, last_manual_;
    std::uint64_t generation_ = 1;
};
}
