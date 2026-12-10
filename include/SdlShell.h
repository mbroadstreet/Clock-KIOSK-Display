#pragma once

#include "ClockView.h"
#include "WeatherProvider.h"

namespace clockdisplay {
// after_first_frame is for process-local SDL event smoke tests, not a CLI option.
int run_sdl(const ConfigSource& source, ConfigSet presets, ClockWeatherEngine& engine, ClockView& view,
            std::shared_ptr<const IWeatherProvider> provider, std::function<void()> after_first_frame = {},
            std::function<std::shared_ptr<const IWeatherProvider>(const Config&)> factory = make_provider);
}
