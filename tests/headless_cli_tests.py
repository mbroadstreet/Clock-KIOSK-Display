"""Exercise the actual CLI under an SDL video driver that cannot initialize."""
import calendar
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import time

exe = Path(sys.argv[1]).resolve()
root = Path(sys.argv[2]).resolve()
fixture = root / "tests/fixtures/spokane-reference.conf"
env = dict(os.environ, SDL_VIDEODRIVER="unavailable-clock-test", TZ="America/Los_Angeles")


def invoke(*args, cwd=root, expected=0, diagnostic=""):
    result = subprocess.run([str(exe), *map(str, args)], cwd=cwd, env=env, text=True, capture_output=True, timeout=10)
    if result.returncode != expected or diagnostic not in result.stderr:
        raise AssertionError((args, result.returncode, result.stdout, result.stderr))
    if expected == 0 and result.stderr:
        raise AssertionError(result.stderr)
    return result.stdout


def dimensions(path):
    data = path.read_bytes()
    assert data[:16] == b"\x89PNG\r\n\x1a\n\x00\x00\x00\x0dIHDR", path
    return struct.unpack(">II", data[16:24])


with tempfile.TemporaryDirectory(prefix="cli-clock-", dir=Path.cwd()) as tmp:
    work = Path(tmp)
    png = work / "reference.png"
    assert invoke("--version").startswith("clock-kiosk-display ")
    assert not invoke("--config", fixture, "--validate-config")
    assert not invoke("--render-png", png, "--config", fixture, "--render-time", "2026-12-09T04:15:50")
    assert dimensions(png) == (480, 320)
    epoch = calendar.timegm(time.strptime("2026-12-09T12:15:50", "%Y-%m-%dT%H:%M:%S"))
    again = work / "epoch.png"
    invoke("--render-png", again, "--config", fixture, "--render-time", epoch)
    assert png.read_bytes() == again.read_bytes()
    for name, flags in [("compact", ["--preset", "compact_text"]), ("overlay", ["--render-overlay"])]:
        path = work / (name + ".png")
        invoke("--render-png", path, "--config", fixture, "--render-time", epoch, *flags)
        assert dimensions(path) == (480, 320) and png.read_bytes() != path.read_bytes()
    print("PASS validation, video-independent render, fixed local/epoch parity, compact and overlay")

    for args, diagnostic in [
        (("--version", "--windowed"), "takes no other options"),
        (("--fullscreen", "--windowed"), "conflicting option"),
        (("--validate-config", "--render-png", work / "refused.png"), "conflicting or repeated commands"),
        (("--config", "--validate-config"), "missing value"),
        (("--validate-config", "--bogus"), "unknown option"),
        (("--render-time", epoch), "require --render-png"),
        (("--config", work / "missing.conf", "--validate-config"), "cannot open"),
        (("--preset", "missing", "--validate-config"), "unknown CLI preset"),
        (("--render-png", work / "refused.png", "--render-time", "2026-03-08T02:30:00"), "DST gap"),
    ]:
        invoke(*args, expected=1, diagnostic=diagnostic)
    assert not (work / "refused.png").exists()
    print("PASS nine invalid CLI or input cases with no PNG side effect")

    config_dir = work / "config"
    config_dir.mkdir()
    auto = config_dir / "clock-kiosk-display.conf"
    env["XDG_CACHE_HOME"] = str(work / "network-weather-cache")
    auto.write_text("[location]\nmode = query\nquery = New York\ncountry_code = US\n[weather]\nprovider = open_meteo\n", encoding="utf-8")
    assert not invoke("--validate-config", cwd=work)
    invoke("--render-png", work / "offline-open-meteo.png", cwd=work)
    assert dimensions(work / "offline-open-meteo.png") == (480, 320)
    # Fontconfig may create its own sibling cache on Bullseye.
    assert not (work / "network-weather-cache" / "clock-kiosk-display").exists()
    with auto.open("a", encoding="utf-8") as config:
        config.write("commercial_redistribution = true\n")
    invoke("--validate-config", cwd=work, expected=1, diagnostic="disabled for commercial")
    auto.write_text("[weather]\nfile_path = missing.json\n", encoding="utf-8")
    invoke("--validate-config", cwd=work, expected=1, diagnostic="weather input rejected")
    auto.unlink()
    assert not invoke("--validate-config", cwd=work)
    print("PASS implicit config absence, provider and bad weather fail closed")
print("3/3 cases passed")
