# Localization guide

v1 ships one locale, `en`. Add display strings through `include/Strings.h` and
`src/Strings.cpp` (M3), not scattered literals inside layout/rendering. Include
status/help, badges, weekday abbreviations, condition labels and AM/PM. Preserve
CLI flags, config keys, provider fields, cache IDs and exit codes unlocalized.

At a later locale addition, register a string table and deterministic time/date
formatter. Preserve ISO dates until deriving a weekday in the forecast location;
do not reinterpret them in the host timezone. Keep 12/24-hour and leading-zero
flags independent. Add formatting vectors for midnight/noon, day rollover and
DST, and Pango glyph coverage/extent checks at 480×320 and responsive widths.
Test longer labels and directionality with the actual fonts before changing the
schema. Machine-readable output remains locale-invariant.
