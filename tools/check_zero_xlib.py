"""Audit a locally built ELF and optional project archives against Xlib exports."""
import argparse
import os
from pathlib import Path
import re
import subprocess

NEEDED = re.compile(r"\(NEEDED\).*\[([^\]]+)\]")
X_LIB = re.compile(r"lib(?:X[^/]*|xcb(?:-[^/]*)?)\.so(?:\.\S+)?$")
UNDEFINED = re.compile(r"^\s*[Uwv]\s+(\S+)\s*$", re.M)
DEFINED = re.compile(r"^\s*[0-9a-fA-F]+\s+\w\s+(\S+)\s*$", re.M)


def command(*args, show=True):
    p = subprocess.run(list(map(str, args)), check=True, text=True, capture_output=True,
                       env=dict(os.environ, LC_ALL="C"), timeout=30)
    if p.stderr:
        raise RuntimeError(f"{args[0]} reported: {p.stderr}")
    if show:
        print(f"\n$ {' '.join(map(str, args))}\n{p.stdout.rstrip()}")
    return p.stdout


def names(regex, output):
    return {name.split("@", 1)[0] for name in regex.findall(output)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("elf", type=Path)
    parser.add_argument("archives", nargs="*", type=Path)
    parser.add_argument("--xlib", type=Path, help="Xlib export source when absent from the loader closure")
    args = parser.parse_args()
    elf = args.elf.resolve(strict=True)
    static = command("nm", "-u", elf)
    dynamic = command("nm", "-D", "-u", elf)
    needed = NEEDED.findall(command("readelf", "-d", elf))
    closure = command("ldd", elf)
    if not needed or "not found" in closure:
        raise RuntimeError("incomplete ELF or loader evidence")
    linked = dict(re.findall(r"^\s*(\S+)\s+=>\s+(/\S+)\s+\(", closure, re.M))
    libraries = {name: path for name, path in linked.items() if X_LIB.fullmatch(name)}
    if args.xlib:
        libraries["libX11 (explicit export reference)"] = args.xlib.resolve(strict=True)
    if not any(re.match(r"libX11(?:\.so| \()", name) for name in libraries):
        raise RuntimeError("no Xlib reference export set; provide --xlib")
    exports = set()
    for library in libraries.values():
        exports.update(names(DEFINED, command("nm", "-D", "--defined-only", library, show=False)))
    if not {"XOpenDisplay", "XCloseDisplay", "XNextEvent"} <= exports:
        raise RuntimeError("expected Xlib reference exports not found")

    print(f"\nX11/XCB reference exports: {len(exports)} unique symbol names")
    print("DT_NEEDED: " + ", ".join(needed))
    transitive = sorted(name for name in linked if X_LIB.fullmatch(name) and name not in needed)
    print("Transitive X11/XCB (ldd): " + (", ".join(transitive) or "none"))
    direct = [name for name in needed if X_LIB.fullmatch(name) or name.startswith("librsvg")]
    print(f"Direct X11/XCB or librsvg DT_NEEDED hits: {len(direct)} {direct}")
    print("Allowed direct libcurl: " + (", ".join(name for name in needed if name.startswith("libcurl.so.")) or "none"))
    checks = [("nm -u", static), ("nm -D -u", dynamic)]
    for archive in args.archives:
        checks.append((f"nm -u {archive.name}", command("nm", "-u", archive.resolve(strict=True))))
    failed = bool(direct)
    for label, output in checks:
        unresolved = names(UNDEFINED, output)
        if not unresolved:
            raise RuntimeError(f"no undefined symbols were decoded from {label}")
        hits = sorted(unresolved & exports)
        print(f"{label} Xlib/X11/XCB symbol hits: {len(hits)} {hits} ({len(unresolved)} undefined symbols checked)")
        failed |= bool(hits)
        if label.startswith("nm -u libclock_") and label != "nm -u libclock_open_meteo.a":
            curl = sorted(name for name in unresolved if name.startswith("curl_"))
            print(f"{label} curl symbol hits: {len(curl)} {curl}")
            failed |= bool(curl)
    return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())
