"""Bake the pinned single-path Weather Icons into deterministic Cairo operations."""

import argparse
import math
from pathlib import Path
import re
import xml.etree.ElementTree as ET

NUMBER = re.compile(r"[+-]?(?:[0-9]+(?:\.[0-9]*)?|\.[0-9]+)(?:[eE][+-]?[0-9]+)?")
COMMANDS = "MmLlHhVvCcSsQqTtAaZz"
# Only these base glyphs have independently separable precipitation contours.
AUDITED = {"wi-rain": (4, "Rain"), "wi-showers": (7, "Rain"),
           "wi-sprinkle": (4, "Rain"), "wi-snow": (8, "Snow"), "wi-sleet": (8, "Snow")}


class Tokens:
    def __init__(self, data):
        self.data = data
        self.pos = 0

    def peek(self):
        while self.pos < len(self.data) and self.data[self.pos] in " \n\r\t,":
            self.pos += 1
        return self.data[self.pos:self.pos + 1]

    def number(self):
        self.peek()
        match = NUMBER.match(self.data, self.pos)
        if not match:
            raise ValueError(f"expected path number at offset {self.pos}")
        self.pos = match.end()
        value = float(match[0])
        if not math.isfinite(value):
            raise ValueError("non-finite path number")
        return value

    def flag(self):
        c = self.peek()
        if c not in ("0", "1"):
            raise ValueError(f"expected arc flag at offset {self.pos}")
        self.pos += 1
        return c == "1"


def arc(start, end, rx, ry, angle, large, sweep):
    """SVG endpoint-to-center conversion, followed by <=90 degree cubics."""
    if start == end:
        return []
    rx, ry = abs(rx), abs(ry)
    if not rx or not ry:
        return [("Line", *end)]
    phi = math.radians(angle % 360)
    c, s = math.cos(phi), math.sin(phi)
    dx, dy = (start[0] - end[0]) / 2, (start[1] - end[1]) / 2
    x, y = c * dx + s * dy, -s * dx + c * dy
    ratio = math.hypot(x / rx, y / ry)
    if ratio > 1:
        rx, ry = rx * ratio, ry * ratio
    u, v = x / rx, y / ry
    squared = u * u + v * v
    fac = math.sqrt(max(0.0, (1 - squared) / squared)) * (-1 if large == sweep else 1)
    cxp, cyp = fac * rx * v, -fac * ry * u
    cx = c * cxp - s * cyp + (start[0] + end[0]) / 2
    cy = s * cxp + c * cyp + (start[1] + end[1]) / 2
    first = math.atan2((y - cyp) / ry, (x - cxp) / rx)
    last = math.atan2((-y - cyp) / ry, (-x - cxp) / rx)
    turn = (last - first) % math.tau if sweep else -((first - last) % math.tau)
    count = max(1, math.ceil(abs(turn) / (math.pi / 2)))
    step = turn / count

    def point(t, skew):
        a = rx * (math.cos(t) - skew * math.sin(t))
        b = ry * (math.sin(t) + skew * math.cos(t))
        return cx + c * a - s * b, cy + s * a + c * b

    k = 4 / 3 * math.tan(step / 4)
    return [("Cubic", *point(first + i * step, k), *point(first + (i + 1) * step, -k),
             *(end if i + 1 == count else point(first + (i + 1) * step, 0))) for i in range(count)]


def parse_path(data):
    ts = Tokens(data)
    subpaths = []
    p = start = (0.0, 0.0)
    previous = cmd = ""
    control = p
    while (token := ts.peek()):
        if token in COMMANDS:
            cmd = token
            ts.pos += 1
        elif not cmd:
            raise ValueError("expected a path command")
        upper = cmd.upper()
        if not subpaths and upper != "M":
            raise ValueError("path must start with moveto")

        def xy():
            x, y = ts.number(), ts.number()
            return (x + p[0], y + p[1]) if cmd.islower() else (x, y)

        def reflect():
            return 2 * p[0] - control[0], 2 * p[1] - control[1]

        if upper == "M":
            p = start = xy()
            subpaths.append([("Move", *p)])
            cmd = "l" if cmd.islower() else "L"
        elif upper == "Z":
            subpaths[-1].append(("Close",))
            p = start
            cmd = ""
        elif upper in ("L", "H", "V"):
            if upper == "L":
                p = xy()
            else:
                n = ts.number()
                axis = int(upper == "V")
                values = list(p)
                values[axis] = n + p[axis] if cmd.islower() else n
                p = tuple(values)
            subpaths[-1].append(("Line", *p))
        elif upper in ("C", "S"):
            first = xy() if upper == "C" else reflect() if previous in ("C", "S") else p
            control, p = xy(), xy()
            subpaths[-1].append(("Cubic", *first, *control, *p))
        elif upper in ("Q", "T"):
            q = xy() if upper == "Q" else reflect() if previous in ("Q", "T") else p
            end = xy()
            c1 = tuple(a + 2 / 3 * (b - a) for a, b in zip(p, q))
            c2 = tuple(a + 2 / 3 * (b - a) for a, b in zip(end, q))
            subpaths[-1].append(("Cubic", *c1, *c2, *end))
            control, p = q, end
        elif upper == "A":
            rx, ry, angle = ts.number(), ts.number(), ts.number()
            large, sweep = ts.flag(), ts.flag()
            end = xy()
            subpaths[-1].extend(arc(p, end, rx, ry, angle, large, sweep))
            p = end
        previous = upper
    if not subpaths:
        raise ValueError("empty path")
    return subpaths


def moon_ids(alt):
    suffixes = ["new", *(f"waxing-crescent-{i}" for i in range(1, 7)), "first-quarter",
                *(f"waxing-gibbous-{i}" for i in range(1, 7)), "full",
                *(f"waning-gibbous-{i}" for i in range(1, 7)), "third-quarter",
                *(f"waning-crescent-{i}" for i in range(1, 7))]
    if not alt:
        suffixes[6] = "waxing-6"  # Upstream #240: byte-identical to outline slot 5.
    return [f"wi-moon-{'alt-' if alt else ''}{name}" for name in suffixes]


def generate(svg_dir):
    out = ["// Generated from the pinned SVGs; do not edit.\n#pragma once\n",
           "#include <cstddef>\n#include <string_view>\n\nnamespace clockdisplay::baked {\n",
           "enum class Op { Move, Line, Cubic, Close };\n",
           "enum class Accent { None, Rain, Snow };\n",
           "struct PathOp { Op op; double p[6]; };\n",
           "struct Glyph { std::string_view id; const PathOp* ops; std::size_t size, cloud_end; Accent accent; bool even_odd; };\n"]
    glyphs = []
    svg = "{http://www.w3.org/2000/svg}"
    # The consumer binary-searches IDs, not filenames with a .svg suffix.
    for index, file in enumerate(sorted(svg_dir.glob("*.svg"), key=lambda path: path.stem)):
        root = ET.parse(file).getroot()
        if (root.tag != svg + "svg" or len(root) != 1 or root[0].tag != svg + "path" or len(root[0]) or
                root.get("viewBox", "").split() != ["0", "0", "30", "30"] or
                set(root.attrib) - {"id", "style", "version", "x", "y", "viewBox", "{http://www.w3.org/XML/1998/namespace}space"} or
                root.get("style", "") not in ("", "enable-background:new 0 0 30 30;") or
                set(root[0].attrib) - {"d", "fill-rule"}):
            raise ValueError(f"unsupported artwork structure: {file.name}")
        rule = root[0].get("fill-rule", "nonzero")
        if rule not in ("nonzero", "evenodd"):
            raise ValueError(f"unsupported fill rule: {file.name}")
        try:
            paths = parse_path(root[0].attrib["d"])
        except ValueError as exc:
            raise ValueError(f"{file.name}: {exc}") from exc
        symbol = f"path_{index}"
        cloud_end, tint = 0, "None"
        if file.stem in AUDITED:
            expected, tint = AUDITED[file.stem]
            if len(paths) != expected or any(p[-1][0] != "Close" for p in paths) or rule != "nonzero":
                raise ValueError(f"audited contour topology changed: {file.name}")
            cloud_end = len(paths[0])
        out.append(f"inline constexpr PathOp {symbol}[] = {{\n")
        for path in paths:
            for op, *coords in path:
                args = ", ".join(format(n if n else 0.0, ".12g") for n in coords)
                out.append(f"    {{Op::{op}, {{{args}}}}},\n")
        out.append("};\n")
        glyphs.append((file.stem, symbol, cloud_end, tint, rule == "evenodd"))
    index = {entry[0]: n for n, entry in enumerate(glyphs)}
    if len(index) != 87 or not set(AUDITED) <= index.keys():
        raise ValueError("expected the pinned set of 87 SVG glyphs")
    out.append("inline constexpr Glyph glyphs[] = {\n")
    for name, symbol, cloud, tint, even in glyphs:
        out.append(f'    {{"{name}", {symbol}, sizeof({symbol}) / sizeof(*{symbol}), {cloud}, Accent::{tint}, {str(even).lower()}}},\n')
    out.append("};\n")
    for alt in (False, True):
        indices = ", ".join(str(index[name]) for name in moon_ids(alt))
        out.append(f"inline constexpr std::size_t moon_{'alt' if alt else 'outline'}[28] = {{{indices}}};\n")
    out.append("}\n")
    return "".join(out)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("svg_dir", type=Path)
    parser.add_argument("header", type=Path)
    args = parser.parse_args()
    text = generate(args.svg_dir)
    args.header.parent.mkdir(parents=True, exist_ok=True)
    tmp = args.header.with_suffix(".tmp")
    tmp.write_bytes(text.encode("ascii"))
    tmp.replace(args.header)


if __name__ == "__main__":
    main()
