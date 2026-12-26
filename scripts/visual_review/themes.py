"""The native TUI's declared themes, mirrored from src/kettle/theme.c.

The control centre paints with kettle tokens; kettle's terminal, dark and
light themes say which colour each token is. Captures run as a truecolor
terminal, so the dark and light themes are their 24-bit colours.
``check_source`` fails when that table no longer matches this mirror, so the
lint can never silently judge screens against a stale palette.
"""

from __future__ import annotations

import re
from pathlib import Path

# Per theme: token -> what a truecolor terminal is told: a 24-bit colour, or
# for the terminal theme one of its own sixteen. A token a theme leaves out is
# the terminal's default colour (None in a capture).
THEMES = {
    "terminal": {"border": 6, "accent": 6, "on_accent": 0, "success": 2, "warning": 3, "danger": 1, "info": 4},
    "dark": {"text": 0xDCE3EA, "muted": 0x93A1AF, "faint": 0x7E8E9D, "surface": 0x12181F, "raised": 0x1B242E,
             "sunken": 0x0C1116, "selection": 0x1D3644, "on_selection": 0xF2F7FA, "border": 0x33414E,
             "accent": 0x5CC8E8, "on_accent": 0x06141A, "success": 0x7BD88F, "warning": 0xF2B84B, "danger": 0xF5776F,
             "info": 0xB79CF0},
    "light": {"text": 0x1C2630, "muted": 0x566472, "faint": 0x606E7C, "surface": 0xFFFFFF, "raised": 0xF1F4F6,
              "sunken": 0xE9EDF0, "selection": 0xD8ECF4, "on_selection": 0x0B1A22, "border": 0xC2CCD4,
              "accent": 0x00708F, "on_accent": 0xFFFFFF, "success": 0x187338, "warning": 0x8C5900,
              "danger": 0xBE2F2B, "info": 0x6B46C1},
}

SIXTEEN = [
    0x000000, 0xCD0000, 0x00CD00, 0xCDCD00, 0x0000EE, 0xCD00CD, 0x00CDCD, 0xE5E5E5,
    0x7F7F7F, 0xFF0000, 0x00FF00, 0xFFFF00, 0x5C5CFF, 0xFF00FF, 0x00FFFF, 0xFFFFFF,
]


def rgb(theme: str, entry: int) -> int:
    return SIXTEEN[entry] if theme == "terminal" else entry


def colour(theme: str, token: str) -> str | None:
    entry = THEMES[theme].get(token)
    return None if entry is None else f"{rgb(theme, entry):06x}"


def mixed(start: int, end: int, percent: int) -> int:
    return sum((((start >> shift & 255) * (100 - percent) + (end >> shift & 255) * percent) // 100) << shift
               for shift in (0, 8, 16))


def shaded_backgrounds(theme: str) -> dict[str, int]:
    """Every background as KT_SHADE darkens it behind a dialog (recede, src/kettle/color.c)."""
    if theme == "terminal":
        return {}
    return {f"{mixed(entry, 0, 20):06x}": mixed(entry, 0, 20) for entry in THEMES[theme].values()}


def tones(theme: str) -> dict[str, dict]:
    """The roles the lint judges by: foreground and background of each."""
    def tone(fg: str, bg: str = "surface") -> dict:
        return {"fg": colour(theme, fg), "bg": colour(theme, bg)}
    return {
        "title": tone("accent"),
        "selected": tone("on_selection", "selection"), "warning": tone("warning"),
        "success": tone("success"), "muted": tone("muted"),
    }


# The grounds of changed lines in a diff, and of the part that changed: the
# percentages ground() in src/tui/diff_draw.c mixes into the surface.
DIFF_GROUNDS = {"success": (10, 26), "danger": (11, 28)}


def diff_grounds(theme: str) -> set[str]:
    if theme == "terminal":
        return set()
    entries = THEMES[theme]
    return {f"{mixed(entries['surface'], entries[token], percent):06x}"
            for token, percents in DIFF_GROUNDS.items() for percent in percents}


def declared_colours(theme: str) -> set[str | None]:
    entries = THEMES[theme].values()
    shaded = shaded_backgrounds(theme)
    return {None, *(f"{rgb(theme, entry):06x}" for entry in entries), *shaded, *diff_grounds(theme),
            *(f"{mixed(entry, bg, 50):06x}" for entry in entries for bg in shaded.values())}


def check_source(theme_c: Path) -> list[str]:
    """Tokens in src/kettle/theme.c that differ from this mirror."""
    text = theme_c.read_text()
    drift = []
    for theme, ours in THEMES.items():
        start = text.find(f"const struct kt_theme kt_theme_{theme} = ")
        if start < 0:
            drift.append(f"theme.c no longer declares `const struct kt_theme kt_theme_{theme}`")
            continue
        body = text[start:text.index("}};", start)]
        theirs = {token.lower(): int(value, 0)
                  for token, value in re.findall(r"\[KT_TOKEN_(\w+)\] = \{KT_(?:HEX|INDEX)\((\w+)\)", body)}
        for token in sorted(set(ours) | set(theirs)):
            if ours.get(token) != theirs.get(token):
                drift.append(f"theme.c {theme} {token}: {theirs.get(token)!r} != mirror {ours.get(token)!r}")
    return drift
