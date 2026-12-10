#pragma once

#include "Config.h"
#include <ctime>
#include <string>
#include <string_view>

namespace clockdisplay::en {
std::string_view weekday(int index);
std::string_view condition(int code);
std::string time(const std::tm& local, const Visual& fmt);
std::string date(const std::tm& local, const Visual& fmt);
inline constexpr std::string_view credit = "Weather data by Open-Meteo.com, CC BY 4.0";
inline constexpr std::string_view cached_location = " (cached location)";
inline constexpr std::string_view unavailable = "unavailable", stale = "STALE", expired = "EXPIRED";
inline constexpr std::string_view fresh = "Fresh", missing = "Unavailable";
inline constexpr std::string_view weather = "WEATHER", placeholder = "\u2014";
inline constexpr std::string_view cooldown = "Refresh cooldown active", refreshing = "Refreshing weather";
inline constexpr std::string_view refresh_failed = "Weather refresh failed", reload_failed = "Reload failed";
inline constexpr std::string_view reloaded = "Config reloaded", deferred = "Window settings deferred until restart";
inline constexpr std::string_view preset_failed = "Preset rejected", no_file = "No weather file configured";
inline constexpr std::string_view fullscreen_failed = "Fullscreen change rejected";
inline constexpr std::string_view help_title = "Clock and weather status", preset_label = "Preset: ";
inline constexpr std::string_view provider_label = "Provider: ", freshness_label = "Freshness: ";
inline constexpr std::string_view coords_label = "Coordinates: ", reload_label = "Reload: ", not_reloaded = "Not yet reloaded";
inline constexpr std::string_view help_keys = "F1 Help  F Fullscreen  P Preset  W Refresh\nI Compact  R Reload  Q / Esc Quit";
}
