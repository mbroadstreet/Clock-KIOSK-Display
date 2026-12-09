# Studio controller integration (M4 target)

Normative external ABI: Raspi-Studio-Display `CONTROLLER-CONTRACT.md` v1.0,
SHA-256 `a2d14a2614c79b049162aa9f4b3ba2d3663d1a0b4fcda5bbb4b7577a614737c8`.
`tools/clock-displayctl` is future work. The archived Chromium fallback does
not implement this ABI.

- Exact argument vectors: `start`, `stop`, `status --is-active`. Reject others
  with 2 before mutation; quiet status writes zero stdout bytes for all results.
- `start` returns 0 only after verified liveness/custody and matching requested
  identity, including repeated starts. Fail closed and clean only owned attempts.
- `stop` uses SIGTERM only for revalidated owned work and bounded wait; no implicit
  SIGKILL. Return 0 only for verified clean stop including an idempotent repeat.
- Quiet `status`: 0 for proven active/transitional/residual owned work; 3 only for
  proven clean teardown or verified never-started with no state/proof, managed
  unit or inspected candidate; 1 for inspection, permissions, ownership or
  provenance errors. Missing or corrupt evidence is not inactivity. Status
  does not create or repair lifecycle evidence.
- Use an exclusive `flock` in a safe user-owned `$XDG_RUNTIME_DIR`, atomic
  owner-private `0600` state and kernel identity `(pid,start_ticks,exe_dev,exe_ino)`
  before signaling; use kernel-bound handles when available. No lock FD leaks.
- Resolve the selected active desktop before launch. X11 adapter supplies
  `DISPLAY` and `XAUTHORITY`; Wayland/labwc adapter supplies `WAYLAND_DISPLAY`
  and `XDG_RUNTIME_DIR` plus a validated selected session. Keep that integration
  outside engine/view/switcher; no direct Xlib code. Do not fall back blindly
  from an unresolved backend to a different live session.

Install immutable releases under `~/.local/opt/clock-kiosk-display/releases/<version>/`
with `bin/`, `config/`, `share/`, `provenance/`, and `release.json`; an external
`current` selector can retain the previous immutable release for rollback.
Future schema-1 release manifests use the LINK convention: release version,
source/base commit, build provenance with selection/receipt hashes, and `files`
keyed by release-relative path, each with SHA-256, size, decimal POSIX mode,
UID/GID. Record the manifest self-hash externally; do not let release.json replace
trusted pins. The installer changes selection separately from verifying payload
and source/build provenance.

Promotion requires the Studio v1.0 contract suite on a disposable external
binding with observable owned processes plus adapter-specific fault tests and
native review. GUI/physical acceptance is a separate gate. No live display
changes or installer are included in M2.
