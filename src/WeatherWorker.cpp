#include "WeatherWorker.h"
#include <utility>

namespace clockdisplay {
WeatherWorker::WeatherWorker(std::function<void()> notify)
    : notify_(std::move(notify)), worker_(&WeatherWorker::run, this) {}
WeatherWorker::~WeatherWorker() {
    cancel_.store(true);
    { std::lock_guard<std::mutex> lock(mutex_); stop_ = true; }
    cv_.notify_one();
    worker_.join();
}
void WeatherWorker::configure(std::shared_ptr<const IWeatherProvider> provider, int interval_seconds, std::uint64_t generation) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        provider_ = std::move(provider); interval_ = interval_seconds; generation_ = generation;
        result_.reset(); requested_ = provider_ && provider_->deferred(); running_current_ = false;
        if (!requested_) retry_ = MonoTime::min();
    }
    cv_.notify_one();
}
Snapshot WeatherWorker::prepare(const std::shared_ptr<const IWeatherProvider>& provider) {
    if (!provider) return {};
    std::lock_guard<std::mutex> lock(acquisition_);
    return provider->fetch(cancel_);
}
void WeatherWorker::request() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!provider_ || (running_ && running_current_) || std::chrono::steady_clock::now() < retry_) return;
        requested_ = true;
    }
    cv_.notify_one();
}
bool WeatherWorker::backing_off() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return std::chrono::steady_clock::now() < retry_;
}
void WeatherWorker::stage(std::function<void(const std::atomic<bool>&)> job) {
    { std::lock_guard<std::mutex> lock(mutex_); job_ = std::move(job); }
    cv_.notify_one();
}
bool WeatherWorker::staged() {
    std::lock_guard<std::mutex> lock(mutex_);
    return std::exchange(staged_, false);
}
std::optional<WeatherResult> WeatherWorker::take() {
    std::lock_guard<std::mutex> lock(mutex_);
    return std::exchange(result_, std::nullopt);
}
void WeatherWorker::run() {
    std::unique_lock<std::mutex> lock(mutex_);
    while (!stop_) {
        if (job_) {
            auto job = std::exchange(job_, {});
            lock.unlock();
            job(cancel_);
            lock.lock();
            if (stop_) break;
            staged_ = true;
            lock.unlock();
            notify_();
            lock.lock();
            continue;
        }
        if (!provider_) {
            cv_.wait(lock, [&] { return stop_ || provider_ || job_; });
            continue;
        }
        const auto generation = generation_;
        const auto interrupt = [&] { return stop_ || job_ || generation_ != generation; };
        if (retry_ != MonoTime::min()) cv_.wait_until(lock, retry_, interrupt);
        else cv_.wait_for(lock, std::chrono::seconds(interval_), [&] { return interrupt() || requested_; });
        if (interrupt()) continue;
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
        retry_ = provider->retry_at();
        result_ = WeatherResult{generation, std::move(snapshot), provider->location()};
        lock.unlock();
        notify_();
        lock.lock();
    }
}
}
