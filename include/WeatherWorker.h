#pragma once

#include "WeatherProvider.h"
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>

namespace clockdisplay {
struct WeatherResult { std::uint64_t generation; Snapshot snapshot; std::optional<WeatherLocation> location; };
// One producer, one newest completion slot; only notifier bridges to SDL.
class WeatherWorker {
public:
    explicit WeatherWorker(std::function<void()> notify);
    ~WeatherWorker();
    void configure(std::shared_ptr<const IWeatherProvider> provider, int interval_seconds, std::uint64_t generation);
    Snapshot prepare(const std::shared_ptr<const IWeatherProvider>& provider);
    void request();
    bool backing_off() const;
    void stage(std::function<void(const std::atomic<bool>&)> job);
    bool staged();
    std::optional<WeatherResult> take();
private:
    void run();
    const std::function<void()> notify_;
    mutable std::mutex mutex_;
    std::mutex acquisition_;
    std::condition_variable cv_;
    std::shared_ptr<const IWeatherProvider> provider_;
    std::optional<WeatherResult> result_;
    std::function<void(const std::atomic<bool>&)> job_;
    MonoTime retry_ = MonoTime::min();
    bool staged_ = false;
    std::atomic<bool> cancel_{false};
    int interval_ = 1500;
    std::uint64_t generation_ = 0;
    bool stop_ = false, requested_ = false, running_ = false, running_current_ = false;
    std::thread worker_;
};
}
