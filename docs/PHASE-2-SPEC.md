# Clock-KIOSK-Display — Phase 2 specification

M2 freezes this contract, configuration and build skeleton; it does not ship a
native renderer, network provider, desktop adapter or production release. M3
implements the engine, offline file provider, headless render and SDL shell.
M3.5 refines only the offline display typography and layout below.
M4 implements Open-Meteo, geocoding and the Studio controller adapter.

## Platform and gates

Reference target: Raspberry Pi 3B+ Rev2, 480×320, Bullseye X11, native build with
`-j1`. Confirm physical board revision in the eventual acceptance receipt; no
hardware or timing claim follows from WSL. Validate Trixie Wayland (`labwc`)
later on a spare microSD. Do not include `<X11/...>`, link Xlib directly or refer
to Xlib symbols in our own objects or executable. Gate with `nm -u` / `nm -D -u`
against the Xlib export set and inspect direct `DT_NEEDED` and `ldd` output. Record
any platform SDL/Pango transitive X11 libraries separately: their presence in an
X11-enabled distribution build is not permission to use Xlib or proof of a
Wayland-only dependency closure. Verify the actual Wayland backend independently.

## Four layers

1. `IWeatherProvider`: publishes complete immutable `WeatherSnapshot` values,
   never touches view or SDL. `FileWeatherProvider` (M3) reads fixtures on start,
   periodic refresh and `W`; `OpenMeteoProvider` (M4) owns HTTPS, geocoding and
   provider caching. Both normalize into the same snapshot model.
2. `ClockWeatherEngine`: pure C++17, no SDL, Cairo or libcurl headers. Owns wall
   time sampling, deterministic `DisplayState`, wake deadlines and refresh
   policy; accepts injectable clocks/results. Snapshots include observation and
   retrieval times, resolved zone, current values and ordered daily records.
3. `ClockView`: PangoCairo only; entry point
   `render(cairo_t*, Rect viewport, const DisplayState&, const Config&)`.
   Render derives only from its inputs and the validated font map; obey the
   active Cairo clip. No network, timers, event loop or SDL headers.
4. `SdlShell`: owns window, renderer, one cached `ARGB8888` `SDL_Texture` and
   corresponding Cairo image surface. Use `SDL_ShowCursor(SDL_DISABLE)` and
   `SDL_DisableScreenSaver()`. Headless operations do not create an SDL window.

## Wake, redraw and time

- Target **<1% idle CPU** on Pi 3B+ in steady operation; measure and report,
  not an M2 assertion. Block with `SDL_WaitEventTimeout(engine.next_wakeup_ms())`.
  Wake on the next displayed second boundary, or minute boundary when seconds
  are hidden; account for earlier status expiry or worker events. Round positive
  sub-ms waits up, bound to SDL's timeout type and never 60-FPS poll or busy-spin.
- Use `std::chrono::steady_clock` for poll intervals, manual `W` cooldown (60 s),
  backoff and toast expiry. Sample wall and monotonic time together at existing
  wakes. `abs(Δwall - Δmonotonic) > 2 s` or a local offset change invalidates the
  affected time/date labels and recomputes alignment; no added timer/thread.
- Routine ticking clears and redraws only the Band 1 time sub-rect, clipped to
  that region, and calls `SDL_UpdateTexture` with the matching rect, correctly
  offset source pointer and full surface stride. On presentation copy the
  cached texture; never rely on previous renderer backbuffer contents. Date
  rollover, accepted weather update, resize, expose and hotkeys can invalidate
  the whole frame. Badge/overlay expiry invalidates only affected pixels; no
  redraw if visible state did not change. Clear old bounds if text shrinks.
- One joinable provider worker waits on `std::condition_variable::wait_for`
  (normal interval 1500 s), with a predicate for refresh/reconfiguration/shutdown.
  Serialize requests and coalesce pending triggers; no detached threads. Tag
  results with config generation, discard stale completions, and wake the shell
  via an SDL user event through a shell-owned notifier. On shutdown notify and
  join before freeing provider/event resources; bound in-flight I/O.

## Layout at 480×320 (`studio_dark` compiled default)

Black `#000000` background, fixed bands 109/89/122 px at reference height (34/28/38%
nominal); on resize round the first two proportionally and give the remainder to
Band 3. Use Pango descriptions in points; validate the selected family with
`PangoFontMap`, rejecting silent substitute families on startup/reload. Reference
font is Liberation Sans. At reference size:

| Band | Layout |
|---|---|
| 1 (109 px) | 12 px top inset; centered `Liberation Sans Bold 35` time, `#4F6475`, above centered `Liberation Sans Bold 24` date, `#464C5C`. Place visible ink closer vertically while keeping the M3 time dirty rect unchanged (`x=0`, `y=12`, `480×55` at reference). Defaults show seconds, 12-hour time, no leading hour/month/day zero. |
| 2A Header (26 px) | 4 px side inset (472 px). Center one regular 11 pt `SPOKANE WEATHER` line (`#464C56`, `weather_location`). Add `· STALE` or `· EXPIRED` inline in `#8d5126` when degraded; entering Stale repaints only 2A for the badge, without moving 2B or 3. |
| 2B Current (63 px) | Same insets. Center the weather glyph, the regular `Liberation Sans 26` temperature over the lowercase regular `Liberation Sans 12` condition (`#757475`), and the optional moon glyph (`#5c5a80`). Both icons use 40×40 px boxes on the same centerline, 6 px from the text block. The text ink gap is 5 px, up from 3 px in M3.5, and scales with viewport height. Compact centers the text without icon slots. |
| 3 (122 px) | 4 px side inset (472 px), 10 px bottom inset; 0/3/5/7 equal-width columns, default 7. For `w < 360`, cap 7→5 at `300 ≤ w < 360` and cap to 3 at `w < 300`. Zero hides forecast; preserve other band placement. Assign remainder pixels to columns from left to right. Shade even zero-based columns with `rgba(50, 50, 50, 0.12)` over black; odd columns remain black. Each shows a three-letter English weekday derived from the daily ISO date in regular `Liberation Sans 10` (`#757475`), ~24×24 px glyph, and 12 pt high `#806f6e` and low `#717682`. Append `°F` or `°C` to each value according to its units. |

On resize, round Band 2A proportionally within Band 2 and give the remaining
pixels to Band 2B. Turning only the moon off removes its slot and re-centers the
remaining weather group; configuration keys are defined in the INI schema.
Raise the Band 2A header and its inline badge by 1 px at 480×320. On resize,
round `band2a_height / 26` to the nearest pixel. Paint and repaint only the
intersection of the lifted header envelope and Band 2A (`x=4`, `y=109`,
`472×25` at reference size); the 26 px band itself does not move.

In Band 2B, shift the icon boxes and the temperature/condition stack down 2 px
from center at 480×320 (also in compact for the text stack). On resize, round
`2 × band2b_height / 63` to the nearest pixel and cap the shift to available
space without changing band bounds or the temperature-to-condition ink gap.

The time, date and location header use a stepped blue-grey palette (`#4F6475`,
`#464C5C`, `#464C56`); these are separate solid colors, not a per-glyph gradient.
In each forecast temperature use one centered Pango layout. Digits and the
UTF-8 degree sign use the high/low base color; only the trailing ASCII unit
byte receives a foreground attribute. Derive this tint in sRGB HSL: preserve
hue (0 for achromatic input), set `L' = 0.80 L`, and set
`S' = 1 - 0.90 (1 - S)`. Default suffix colors round to `#6F514F` and
`#515B71`; palette overrides are applied before deriving the tint. Unavailable
values remain placeholders without a suffix.

Draw glyphs via baked Cairo path data, not runtime SVG loads. Default semantic
colors: sun `#8d5126`, moon `#5c5a80`, cloud `#828282`, rain `#446478`, snow
`#b7b6b7`. `twotone` is allowed only if inspected subpath separation preserves
holes/fill and visibly isolates semantic shapes; otherwise apply one semantic
tint. `single` always uses one tint. `I` switches to text-first current/forecast
layout (no weather or moon glyphs); reserve no blank icon column. Offline lunar
phase generation uses UTC, an explicitly pinned new-moon epoch and mean synodic
period. Choose nearest of 28 uniformly spaced phases, wrap at 28. It is an
approximation (phase, not moon altitude/visibility), independent of network.

## Interaction and config

- `F1`: status/help overlay including Open-Meteo CC BY 4.0 credit when using its
  data, provider, age, resolved coordinates and any deferred launch settings.
- `F`: toggle fullscreen only if SDL accepts it; `P`: transactionally cycle the
  configured runtime presets without changing window geometry; `W`: rate-limited
  refresh (also reloads local file for `file`); `I`: toggle compact text view;
  `R`: reload the original source and validate the complete candidate and
  replacement font map before replacing either; `Q`/`Esc`: clean exit.
- CLI: `--config <path>`, `--preset <name>`, `--fullscreen` / `--windowed`,
  `--validate-config`, `--render-png <path>`, `--version`. Invalid/unreadable
  selected startup files fail closed. Conflicting modes or unknown options fail.
  Headless validation returns 0/1, checks config and Pango, and makes no HTTP
  requests; PNG is one headless frame using offline/file/cache data only. No
  live display or controller side effects from headless operation. See
  [config precedence and validation](CONFIG-SCHEMA.md).

## Weather and location

- `[location]` defaults to `coordinates`. A complete valid latitude/longitude
  override wins in either mode; a partial pair is invalid. `query` otherwise
  resolves one Open-Meteo Geocoding API call on startup/accepted `R`, keyed by the
  normalized query with an atomic local cache for offline fallback. Use the first
  valid result in response order; surface chosen coordinates and warn if using
  cached resolution. No GeoIP. Headless actions validate syntax and any local
  inputs but never resolve remotely. A failed runtime resolution with no valid
  cached result leaves the previous generation active.
- HTTPS forecast endpoint `https://api.open-meteo.com/v1/forecast` with location,
  `forecast_days=7`, `current=temperature_2m,weather_code,is_day,wind_speed_10m`,
  `daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max`,
  `timezone=auto`. Units are normalized consistently for live/file/cache data;
  use API `is_day` for current conditions and day glyphs for forecast. WMO families:
  0 clear; 1–2 mostly clear/partly cloudy; 3 overcast; 45/48 fog; 51/53/55 drizzle;
  56/57 freezing drizzle; 61/63/65 rain; 66/67 freezing rain; 71/73/75/77 snow;
  80/81/82 showers; 85/86 snow showers; 95/96/99 thunderstorm; unknown `na`.
- libcurl: `CONNECTTIMEOUT=5`, `TIMEOUT=10`, `NOSIGNAL=1`, `FOLLOWLOCATION=0`;
  validate TLS and status, abort streaming write above 256 KiB, reject malformed
  or incomplete payload and keep the last good snapshot. Backoff 30 s doubling to
  960 s with ±10% jitter, bounded to the range, reset on success; `W` respects
  both its cooldown and a server backoff. Start/refresh failures never blank
  valid prior data immediately.
- Write LKG at `$XDG_CACHE_HOME/clock-kiosk-display/last-good-weather.json`
  (default `~/.cache` when unset). Fresh unique 0600 temp in the same directory,
  write/flush, `fsync`, rename and `fsync` directory; same strategy for geocoding.
  Read only validated snapshots scoped to provider and effective coordinates/zone;
  never mix snapshots across locations. Until stale age, display normally;
  from stale threshold display `STALE`, from expiry display `EXPIRED` and replace
  values with placeholders. Without usable data, display placeholders. Age from
  monotonic elapsed time after acquisition; on cache load use validated fetch
  timestamps to seed age. Do not let a backwards clock correction make data fresh
  again. Attribution applies to cached/derived Open-Meteo data as well.

## Language and integration

English (`en`) only through `include/Strings.h` / `src/Strings.cpp`; see the
[localization guide](LOCALIZATION-GUIDE.md). Managed installation and the Studio
v1.0 contract are in [controller integration](CONTROLLER-INTEGRATION.md). Native
delivery and Open-Meteo commercial eligibility are separate approval gates.
