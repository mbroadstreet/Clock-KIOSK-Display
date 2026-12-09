"""Check SVG parser conversions independently of the app renderer."""
import importlib.util
import math
from pathlib import Path
import re
import sys

src = Path(sys.argv[1])
spec = importlib.util.spec_from_file_location("baker", src / "tools/bake_weather_icons.py")
if spec is None or spec.loader is None:
    raise RuntimeError("could not load the source icon baker")
baker = importlib.util.module_from_spec(spec)
spec.loader.exec_module(baker)


def close(actual, expected):
    assert len(actual) == len(expected) and all(math.isclose(a, b, abs_tol=1e-9) for a, b in zip(actual, expected)), (actual, expected)


geom = baker.parse_path("M 1 2 3 4 h 7 v-2 H 12 V5 l-2 3 L11 9 z m2 3 l1 1 z")
assert geom == [[("Move", 1, 2), ("Line", 3, 4), ("Line", 10, 4), ("Line", 10, 2), ("Line", 12, 2), ("Line", 12, 5),
                 ("Line", 10, 8), ("Line", 11, 9), ("Close",)], [("Move", 3, 5), ("Line", 4, 6), ("Close",)]]
print("PASS absolute/relative moveto, implicit lineto, horizontal/vertical and close")

p = baker.parse_path("m0 0 C1 0 1 1 2 1 s1 1 2 0 c1 0 1 1 2 1 S7 3 8 1 L9 1 S10 2 11 1")[0]
assert p[2] == ("Cubic", 3, 1, 3, 2, 4, 1)
assert p[4] == ("Cubic", 7, 2, 7, 3, 8, 1)
assert p[-1] == ("Cubic", 9, 1, 10, 2, 11, 1)
q = baker.parse_path("M0 0 Q3 3 6 0 t6 0 q3 3 6 0 T24 0")[0]
for segment, expected in zip(q[1:], [(2, 2, 4, 2, 6, 0), (8, -2, 10, -2, 12, 0),
                                      (14, 2, 16, 2, 18, 0), (20, -2, 22, -2, 24, 0)]):
    assert segment[0] == "Cubic"
    close(segment[1:], expected)
print("PASS cubic/quadratic smooth reflection and Cairo cubic conversion")

p = baker.parse_path("M1 0 A1 1 0 012 1 a0 1 0 00-1 0 a1 1 0 00 0 0")[0]
k = 4 / 3 * math.tan(math.pi / 8)
assert len(p) == 3 and p[1][0] == "Cubic" and p[-1] == ("Line", 1, 1)
close(p[1][1:], (1 + k, 0, 2, 1 - k, 2, 1))
p = baker.parse_path("M1 0 a1 1 0 1 1 -1 1")[0]
assert len(p) == 4 and p[-1][-2:] == (0, 1)
for invalid in ["L0 0", "M0", "M0 0 A1 1 0 2 0 0 1", "M0 0 X1 2"]:
    try:
        baker.parse_path(invalid)
    except ValueError:
        continue
    raise AssertionError(invalid)
print("PASS endpoint arcs, sweep/large flags, compact flags, degenerate and invalid forms")

assets = src / "third_party/weather-icons/svg"
header = baker.generate(assets)
ids = re.findall(r'\{"(wi-[^"]+)", path_', header)
assert len(ids) == 87 and ids == sorted(set(ids)) and header == baker.generate(assets)
assert len(baker.moon_ids(True)) == len(baker.moon_ids(False)) == 28
print("PASS 87 unique sorted IDs and deterministic header; both 28-slot moon indexes")
print("4/4 cases passed")
