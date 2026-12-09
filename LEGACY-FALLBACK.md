# Archived Chromium fallback (v1.0)

This branch is archived strictly as a reference and fallback for systems without
native C++17, SDL2, or PangoCairo prerequisites, such as very old Raspbian releases
or minimal/custom Ubuntu images. Active development lives on `main`.

`clock-kiosk.sh` is the Phase 1 legacy controller. It does **not** conform to
Raspi-Studio-Display's `CONTROLLER-CONTRACT.md` v1.0 adapter ABI. Do not use it as
a drop-in replacement for a managed v1.0 adapter.

## Use and rollback

On an isolated compatible Linux/X11 setup, review the legacy account, X11 session,
Chromium dependencies and kiosk content path before any launch. Keep the native
deployment and its config backed up; use a separate directory for this tagged
fallback rather than overwriting the native install. Read the legacy `--help`
and review its process ownership and stop behavior before use: it may affect
other Chromium processes under the legacy kiosk account. Use a dedicated account
and do not run against a shared or managed desktop. For rollback, stop the
fallback safely on its dedicated session before restoring the previously accepted
native release and config; never run both in the same kiosk session.

`html/weather.html` contains a Spokane example preset and loads external
WeatherWidget.io / Forecast7 third-party scripts. Those services and scripts are
not covered by this repository's MIT license. The local clock page does not
require using the weather widget.

## Frozen byte inventory

`html/index.html` and `html/weather.html` intentionally retain original CRLF
bytes. The other pinned files are LF. SHA-256 covers exact file bytes.

| Path | Bytes | SHA-256 |
|---|---:|---|
| `clock-kiosk.sh` | 32239 | `d52389c98e0a80efcfebc44fd552e8bd65d52cd87a010cbbc2d49950f5b461fd` |
| `html/index.html` | 563 | `cea280d5a6601ebe19e307ff16cd09ddcbd62aa4bd0a5404b65b0605cdf49035` |
| `html/script.js` | 623 | `c79f1a9ec6a919e0f37aa83d4deeb5f87e8cf89662968f8f61d02c335ffaf969` |
| `html/styles.css` | 706 | `8c4b9faf31d0178ead750d70acd2c6350ba497cdb1a644baec23b05238c17d76` |
| `html/weather.html` | 919 | `91c9c7d37818278f6b76096488b322a8821b148bd68b14d04d34e5a909b504b8` |
| `tests/test_controllers.py` | 11723 | `01a34af269eae7a916e001352f5d5e749b55f35bb1125bd7659ce3b498c89d67` |
| `tests/test_kiosk_identity.py` | 23204 | `a0f1a29dcf7dfae2198f09acf7fae4170ae45217238ef555f7e644a6822847a0` |
| `tests/test_unclutter_proc.py` | 6328 | `2935a23643a93c7e54a3964ca1811c7f9ce021eee97fe393a3dbeea304c6f5b5` |
