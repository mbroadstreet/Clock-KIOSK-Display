#pragma once

#include "WeatherModel.h"

namespace clockdisplay {
class IWeatherProvider {
public:
    virtual ~IWeatherProvider() = default;
    virtual Snapshot fetch() const = 0;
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
}
