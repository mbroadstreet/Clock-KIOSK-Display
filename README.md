# Clock-KIOSK-Display

A native Raspberry Pi kiosk clock and weather display specified for C++17,
SDL2 and PangoCairo. M2 contains the frozen specification and a build skeleton;
only `--version` works today. Renderer, weather and controller behavior below
are Phase 2 contracts, not shipped features.

| Key | Planned action |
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

With dependencies installed: `cmake -S . -B build`, then
`cmake --build build --parallel 1` and `ctest --test-dir build --output-on-failure`.
