#pragma once

#include "WeatherProvider.h"
#include <functional>

namespace clockdisplay {
// Use one serial acquisition lane (WeatherWorker). Startup/headless seed reads
// do not perform I/O on the network or start the curl runtime.
class OpenMeteoProvider final : public IWeatherProvider {
public:
    explicit OpenMeteoProvider(Config config);
    ~OpenMeteoProvider() override;
    Snapshot seed() const override;
    Snapshot prepare_reload(const std::atomic<bool>& cancel) const override;
    Snapshot fetch() const override;
    Snapshot fetch(const std::atomic<bool>& cancel) const override;
    std::optional<WeatherLocation> location() const override;
    MonoTime retry_at() const override;
    bool deferred() const override { return true; }
private:
    friend struct OpenMeteoTestAccess;
    struct Transport {
        std::string loopback;
        long connect_ms = 5000, total_ms = 10000;
        std::function<MonoTime()> now;
        std::function<double()> jitter;
    };
    OpenMeteoProvider(Config config, Transport transport);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
std::shared_ptr<const IWeatherProvider> make_live_provider(const Config& config);
}
