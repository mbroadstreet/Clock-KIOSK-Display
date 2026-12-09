# Clock-KIOSK-Display

A native Raspberry Pi kiosk clock and weather display using C++17, SDL2 and
PangoCairo. M3 runs offline: use a local weather file or omit it to display the
clock with weather placeholders. Open-Meteo HTTP, geocoding and the Studio
controller are deferred to M4.

| Key | Action |
|---|---|
| F1 | Status, help and weather attribution |
| F | Fullscreen toggle |
| P | Cycle visual presets |
| W | Rate-limited weather refresh |
| I | Toggle icons / compact text |
| R | Reload config and fonts transactionally |
| Q / Esc | Quit |

- [Phase 2 specification](docs/PHASE-2-SPEC.md) and [INI schema](docs/CONFIG-SCHEMA.md)
- [Weather data attribution and terms](docs/WEATHER-ATTRIBUTION.md) (Open-Meteo, CC BY 4.0)
- [Controller integration](docs/CONTROLLER-INTEGRATION.md)
- The separate `legacy/chromium-kiosk` branch is an archived fallback, not a v1.0 Studio adapter.

Project code: [MIT](LICENSE). Vendored Weather Icons are SIL OFL 1.1; see the
third-party notices for attribution and separately licensed upstream material.

Build with CMake ≥3.18, a C++17 compiler, Python ≥3.8 (build-time icon baking),
pkg-config, SDL2, Cairo and PangoCairo development packages. Install the normal
and bold faces of Liberation Sans for the default preset. M3 does not link curl.

```sh
cmake -S . -B build
cmake --build build --parallel 1
(cd build && ctest --output-on-failure)
./build/clock-kiosk-display --config config/clock-kiosk-display.example.conf --validate-config
```

`--config PATH`, `--preset ID` and `--fullscreen` / `--windowed` select the
configuration; relative weather paths are resolved from startup CWD. Without
`--config`, only `config/clock-kiosk-display.conf` is discovered automatically.
For file weather, set `[weather] file_path` to a local Open-Meteo-shaped JSON
file with `current`, `daily`, and their unit objects. It is read at startup and
refreshed on the configured interval or by **W**, with no network requests.

`--version`, `--validate-config` and `--render-png PATH` are headless. With
`--render-png`, `--render-time YYYY-MM-DDTHH:MM[:SS]` uses local time (set `TZ`
for repeatability), or pass integer Unix epoch seconds. `--render-overlay`
shows the F1 panel, and `--preset compact_text` selects the text-first layout.

The synthetic Spokane fixture and its sparse config are in `tests/fixtures/`.
From the repository root:

```sh
TZ=America/Los_Angeles ./build/clock-kiosk-display \
  --config tests/fixtures/spokane-reference.conf --render-time 2026-12-09T04:15:50 \
  --render-png build/spokane-preview.png
python3 tools/check_zero_xlib.py build/clock-kiosk-display \
  build/libclock_core.a build/libclock_view.a build/libclock_shell.a
```

The fixture is not live or derived weather data. The Xlib gate distinguishes
direct symbol imports and direct links from distro-library transitive links.
