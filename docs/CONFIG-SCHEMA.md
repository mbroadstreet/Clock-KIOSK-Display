# Configuration schema (v1)

UTF-8 INI, LF (accept one CR before LF on input). Sections are `[name]`;
assignments use `key = value`. Trim ASCII space/tab at the edges of section,
key and value. Blank lines and whole-line `#`/`;` comments are ignored; no inline
comments (`#` starts a color value), quoting, escaping, variable interpolation,
BOM, NUL, or includes. Keys, section names, enum tokens and IDs are lowercase
and case-sensitive. Reject unknown or duplicate sections/keys and invalid
values, even if a CLI override could hide them. Integers are base-10; finite
coordinates use period decimal. Booleans are exactly `true` / `false`. Relative
paths are literal and resolve from startup CWD, not the INI location. Optional
fields are omitted rather than given empty values unless explicitly noted.

| Section | Key | Default | Allowed / constraints |
|---|---|---|---|
| `window` | `width`, `height` | `480`, `320` | Integers 240–7680, 160–4320; startup only |
| `window` | `fullscreen` | `true` | Boolean; startup only except live `F` |
| `display` | `locale` | `en` | `en` only |
| `display` | `font_family` | `Liberation Sans` | Nonempty text, exact usable family in Pango; normal and bold required |
| `display` | `show_seconds`, `use_24h` | `true`, `false` | Booleans |
| `display` | `time_leading_zero`, `date_leading_zero` | `false`, `false` | Booleans; minutes/seconds always pad |
| `display` | `margin_top_px` | `12` | Integer 0–64; must leave usable time/date space in live/reference viewport |
| `display` | `time_size_pt`, `date_size_pt` | `35`, `24` | Integer 8–96; bold `font_family` face. Validate visible ink in the time/date rectangles and line width in the live/reference viewport. |
| `display` | `weather_temp_size_pt` | `26` | Integer 8–28; regular `font_family` face for the Band 2B current temperature only. The Band 2B condition is fixed at 12 pt at the reference size; the Band 2A header remains 11 pt. |
| `display` | `forecast_day_size_pt` | `10` | Integer 8–16; regular `font_family` face for weekday labels. High/low temperatures stay at 12 pt, with `F` or `C` after the degree sign. The suffix tint is derived from each high/low color as specified in Phase 2. |
| `display` | `forecast_days` | `7` | `0`, `3`, `5`, `7`; responsive cap specified in Phase 2 spec |
| `display` | `show_icons`, `show_moon_phase` | `true`, `true` | Booleans; moon also hidden when icons are off |
| `display` | `moon_icon_style` | `outline` | `outline`, `alt` |
| `display` | `icon_color_mode` | `twotone` | `twotone`, `single` |
| `display` | `toast_seconds` | `4` | Integer 1–30, steady-clock deadline |
| `palette` | `background`, `time`, `date`, `weather_text`, `weather_location` | `#000000`, `#4F6475`, `#464C5C`, `#757475`, `#464C56` | Exact `#RRGGBB`, hex case-insensitive |
| `palette` | `weather_badge`, `forecast_high`, `forecast_low` | `#8d5126`, `#806f6e`, `#717682` | Same color grammar; `weather_high` and `weather_low` are aliases for `forecast_high` and `forecast_low`. |
| `colors` | Same keys as `palette` | Same defaults | Both sections may coexist; duplicate semantic keys across both are invalid. Use `weather_location` for the Band 2A header only. |
| `palette` | `icon_sun`, `icon_moon`, `icon_cloud`, `icon_rain`, `icon_snow` | `#8d5126`, `#5c5a80`, `#828282`, `#446478`, `#b7b6b7` | Same color grammar |
| `location` | `mode` | `coordinates` | `coordinates`, `query` |
| `location` | `latitude`, `longitude` | `47.6588`, `-117.4260` in coordinate mode when neither supplied | Pair only; finite within ±90°, ±180°. Explicit pair wins in any mode. No implicit pair in query mode |
| `location` | `query` | Omitted | 3–100 UTF-8 characters; required in query mode without an explicit pair |
| `location` | `country_code` | Omitted | Two uppercase ASCII letters; optional Open-Meteo geocoding country filter, ignored for explicit coordinates |
| `location` | `label` | `Spokane` for default location | Optional 1–48 UTF-8 characters; absent with custom pair uses `WEATHER` as the only place label; absent with resolved query uses resolved place name |
| `weather` | `provider` | `file` | `file`, `open_meteo`; network path ships in M4 |
| `weather` | `file_path` | Omitted | Nonempty literal path when supplied; supplied unreadable/invalid startup input fails, omitted starts with no file snapshot |
| `weather` | `temperature_unit` | `fahrenheit` | `fahrenheit`, `celsius`; same semantic units for both providers |
| `weather` | `poll_seconds` | `1500` | Integer 60–86400 |
| `weather` | `refresh_cooldown_seconds` | `60` | Integer 1–3600; never bypass retry backoff |
| `weather` | `stale_seconds`, `expire_seconds` | `3600`, `21600` | Integers 60–604800; `poll_seconds < stale_seconds < expire_seconds` |
| `weather` | `commercial_redistribution` | `false` | Boolean policy gate; `true` must not enable the public non-commercial endpoint |
| `presets` | `order` | `studio_dark,compact_text` | Ordered comma-separated unique IDs (`[a-z][a-z0-9_]{0,31}`), max 16, empty disables cycling |
| `presets` | `initial` | First effective ID (`studio_dark` by default) | Omit for first; otherwise an ID in `order`; invalid when order is empty |
| `preset.<id>` | Visual overrides | Compiled `studio_dark` is base restore; `compact_text` disables icons | Any `display` key except `locale`, and any palette key, unqualified or with `display.` / `palette.` / `colors.` qualifier. Duplicate semantic keys invalid. Define each custom ID listed |

Start with compiled defaults and built-in presets. Load an explicit `--config`,
or discover `config/clock-kiosk-display.conf` relative to startup CWD if it exists.
The shipped `*.example.conf` is not loaded automatically. Apply sparse file
assignments over defaults, preserving absent keys; validate every supplied value.
Reapply original CLI overrides; `--preset` takes precedence over `initial` and
`--fullscreen` / `--windowed` override file mode. Build an effective visual base,
then apply selected preset overrides; omitted preset values always inherit from
that base, not the previously active preset. A standalone preset file is an
ordinary sparse launch config and is not opened by `P`.

`P` selects next ordered ID with wrap; 0/1 IDs is a no-op. Validate candidate
layout and font map first; on failure retain prior config, provider, fonts and
selected preset. `R` uses the same selected startup path or no-file defaults,
rebuilds the full candidate with CLI replay, and restores startup preset choice
on success (temporary P/I selection is not persisted). `R` keeps the live
window/geometry and reports deferred launch-only changes; validate the candidate
against the live viewport before commit. Reject invalid path, coordinate pair,
font or unusable extents before swapping. Stage provider generation changes,
discard old completions after swap and leave prior state intact on any failure.
`P`/`R` never rewrite an INI. Never launch or geocode in `--validate-config`.
