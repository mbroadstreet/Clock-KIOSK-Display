#include "WeatherWorker.h"
#include <utility>

namespace clockdisplay {
WeatherWorker::WeatherWorker(std::function<void()> notify)
    : notify_(std::move(notify)), worker_(&WeatherWorker::run, this) {}
WeatherWorker::~WeatherWorker() {
    { std::lock_guard<std::mutex> lock(mutex_); stop_ = true; }
    cv_.notify_one();
    worker_.join();
}
void WeatherWorker::configure(std::shared_ptr<const IWeatherProvider> provider, int interval_seconds, std::uint64_t generation) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        provider_ = std::move(provider); interval_ = interval_seconds; generation_ = generation;
        result_.reset(); requested_ = false; running_current_ = false;
    }
    cv_.notify_one();
}
Snapshot WeatherWorker::prepare(const std::shared_ptr<const IWeatherProvider>& provider) {
    if (!provider) return {};
    std::lock_guard<std::mutex> lock(acquisition_);
    return provider->fetch();
}
void WeatherWorker::request() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!provider_ || (running_ && running_current_)) return;
        requested_ = true;
    }
    cv_.notify_one();
}
std::optional<WeatherResult> WeatherWorker::take() {
    std::lock_guard<std::mutex> lock(mutex_);
    return std::exchange(result_, std::nullopt);
}
void WeatherWorker::run() {
    std::unique_lock<std::mutex> lock(mutex_);
    while (!stop_) {
        if (!provider_) {
            cv_.wait(lock, [&] { return stop_ || provider_; });
            continue;
        }
        const auto generation = generation_;
        cv_.wait_for(lock, std::chrono::seconds(interval_), [&] { return stop_ || requested_ || generation_ != generation; });
        if (stop_ || generation_ != generation) continue;
        requested_ = false;
        running_ = running_current_ = true;
        const auto provider = provider_;
        lock.unlock();
        Snapshot snapshot;
        try { snapshot = prepare(provider); }
        catch (const std::exception&) { /* A failed read is a result, not a replacement snapshot. */ }
        lock.lock();
        running_ = running_current_ = false;
        if (stop_ || generation_ != generation) continue;
        result_ = WeatherResult{generation, std::move(snapshot)};
        lock.unlock();
        notify_();
        lock.lock();
    }
}
}
