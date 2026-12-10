#pragma once

#include "WeatherModel.h"
#include <atomic>

namespace clockdisplay {
class IWeatherProvider {
public:
    virtual ~IWeatherProvider() = default;
    virtual Snapshot fetch() const = 0;
    virtual Snapshot fetch(const std::atomic<bool>&) const { return fetch(); }
    virtual Snapshot seed() const { return fetch(); }
    virtual Snapshot prepare_reload(const std::atomic<bool>&) const { return seed(); }
    virtual std::optional<WeatherLocation> location() const { return {}; }
    virtual MonoTime retry_at() const { return MonoTime::min(); }
    virtual bool deferred() const { return false; }
};
class FileWeatherProvider final : public IWeatherProvider {
public:
    FileWeatherProvider(std::filesystem::path path, TemperatureUnit units);
    Snapshot fetch() const override;
    Snapshot load_at(WallTime wall, MonoTime mono) const;
private:
    std::filesystem::path path_;
    TemperatureUnit units_;
};
std::shared_ptr<const IWeatherProvider> make_provider(const Config& config);
WeatherSnapshot parse_weather(std::string_view input, TemperatureUnit units);
}
