#!/usr/bin/env python3
# The Hombre Operating System.
# Copyright © 2026 Adam Waldenberg and Adeptum AB.
#
# SPDX-License-Identifier: GPL-3.0-or-later
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <https://www.gnu.org/licenses/>.
#
# Website: https://www.adeptum.se
# Contact: info@adeptum.se

# Compiles the theme folders into constexpr headers.
#
#   skins/<skin>/skin.json   what a theme of the skin may and must give, and
#                            the skin's reference pictures (nine-slice PNGs)
#   themes/defaults.json     the 3.1 DrawInfo pens and menu colours
#   themes/<name>/theme.json one theme: names, order, skin, base, follow
#                            mode, colours, monitor colours, picture overrides
#
# Any number of theme roots may be given with --themes; a theme is a
# folder in one of them. The headers written are
#
#   theme_list.hpp     the Theme enum, the count, the default, skin and
#                      follow mode of every theme
#   theme_names.hpp    shown names, prefs names and aliases
#   theme_colours.hpp  the 3.1 defaults, one 32-colour table and one set of
#                      monitor colours per theme
#   chrome_themes.hpp  the nine-slice tables of the skins, the overrides of
#                      the themes and the picture set of every theme
#   toolbar_icons.hpp  the drawer toolbar icons of the skins that have them
#
# The PNG palette only keeps the pictures viewable; a pixel is a role and its
# palette index means what nine_slice.hpp says it means: 1 + n is a chrome
# pen, and the four indexes 25..28 name caller pens, where 0 leaves the pixel
# untouched. A header is written only when its text changed, and nothing is
# written when anything is wrong. --check validates and writes nothing.

import argparse
import json
import os
import re
import struct
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"
CALLER_PENS = 4
IDENTIFIER = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
COLOUR = re.compile(r"^#[0-9A-Fa-f]{6}$")
PEN_CONSTANT = re.compile(r"constexpr\s+u(?:8|32)\s+(k[A-Za-z0-9_]+)\s*=\s*(\d+)\s*;")
FOLDER = re.compile(r"^[a-z][a-z0-9_]*$")
PREFS_NAME = re.compile(r"^[a-z0-9][a-z0-9_-]{0,23}$")

# What a folder, an enum or an element name may not be: a C++ keyword, or a
# name the generated headers use for something else.
CPP_KEYWORDS = frozenset("""
    alignas alignof and and_eq asm auto bitand bitor bool break case catch char
    char8_t char16_t char32_t class compl concept const consteval constexpr
    constinit const_cast continue co_await co_return co_yield decltype default
    delete do double dynamic_cast else enum explicit export extern false float
    for friend goto if inline int long mutable namespace new noexcept not
    not_eq nullptr operator or or_eq private protected public register
    reinterpret_cast requires return short signed sizeof static static_assert
    static_cast struct switch template this thread_local throw true try typedef
    typeid typename union unsigned using virtual void volatile wchar_t while
    xor xor_eq
""".split())
# The integer types and the namespace the generated pictures name.
GENERATED_FOLDERS = frozenset({"skins", "overrides", "u8", "u16", "u32"})
GENERATED_ELEMENTS = GENERATED_FOLDERS | {"NineSlice"}
# A skin folder also names a struct, ThemePictures among them.
GENERATED_SKINS = GENERATED_FOLDERS | {"theme"}

MAX_THEMES = 200
NAME_LENGTH = 16

TOOLBAR_ICONS = ("parent", "view_icons", "view_list", "new_drawer", "information", "delete")
TOOLBAR_SIDE = 16

DRAWINFO_PENS = [
    "DetailPen", "BlockPen", "TextPen", "ShinePen", "ShadowPen", "FillPen",
    "FillTextPen", "BackgroundPen", "HighlightTextPen", "BarDetailPen",
    "BarBlockPen", "BarTrimPen",
]
MENU_PENS = ["kMenuPaperPen", "kMenuLabelPen", "kMenuLitPen", "kMenuGhostPen"]

FOLLOW_MODES = ["pens", "shift", "fixed"]
FOLLOW_ENUM = {"pens": "Pens", "shift": "Shift", "fixed": "Fixed"}

# The monitor colours a skin may ask for, in the order of the generated struct.
MONITOR_KEYS = ["backdrop", "shadow", "warning", "track", "selection", "knob",
                "frame", "pale", "light"]

THEME_KEYS = {"name", "prefs", "aliases", "enum", "order", "default", "skin",
              "base", "follow", "colors", "monitor", "elements"}
SKIN_KEYS = {"enum", "follow", "monitor", "elements"}
ELEMENT_KEYS = {"image", "slice", "min", "small"}
# A skin's element may also say that painters read its pixels as chrome pens.
SKIN_ELEMENT_KEYS = ELEMENT_KEYS | {"strip"}

GENERATED = "// Generated by tools/mktheme.py from themes/*/theme.json. Do not edit."


class ThemeError(Exception):
    pass


def fail(message):
    raise ThemeError(message)


def check_name(path, what, name, reserved):
    # A name that becomes a C++ identifier in a generated header.
    if name in CPP_KEYWORDS:
        fail(f"{path}: {what} {name!r} is a C++ keyword")
    if name in reserved:
        fail(f"{path}: {what} {name!r} is a name the generated headers use")


class DuplicateKey(Exception):
    pass


def object_pairs(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise DuplicateKey(key)
        result[key] = value
    return result


def load_json(path):
    try:
        text = Path(path).read_text(encoding="utf-8")
    except OSError as error:
        fail(f"{path}: {error.strerror}")
    except UnicodeDecodeError:
        fail(f"{path}: not UTF-8 text")
    try:
        value = json.loads(text, object_pairs_hook=object_pairs)
    except json.JSONDecodeError as error:
        fail(f"{path}: {error}")
    except DuplicateKey as error:
        fail(f"{path}: duplicate key {error.args[0]!r}")
    if not isinstance(value, dict):
        fail(f"{path}: needs an object")
    return value


def check_keys(path, where, value, allowed):
    unknown = sorted(set(value) - allowed)
    if unknown:
        fail(f"{path}: {where}unknown keys {unknown}")


def pen_table(path):
    try:
        text = Path(path).read_text(encoding="utf-8")
    except OSError as error:
        fail(f"{path}: {error.strerror}")
    pens = {match.group(1): int(match.group(2)) for match in PEN_CONSTANT.finditer(text)}
    if "kChromeBase" not in pens or "kChromeCount" not in pens:
        fail(f"{path}: no kChromeBase or kChromeCount")
    return pens


class Pens:
    # The 32 theme colours: the pens kScreenBar0 to kTitleInactive.
    def __init__(self, path):
        pens = pen_table(path)
        self.path = path
        self.values = pens
        by_value = {}
        for name, value in pens.items():
            if name != "kChromeBase":
                by_value.setdefault(value, name)
        self.low = pens["kScreenBar0"]
        self.high = pens["kTitleInactive"]
        self.base = pens["kChromeBase"]
        self.count = pens["kChromeCount"]
        for value in range(self.low, self.high + 1):
            if value not in by_value:
                fail(f"{path}: no pen for value {value}")
        self.order = [by_value[value] for value in range(self.low, self.high + 1)]
        self.window = [name for name in self.order if pens[name] >= self.base]
        self.screen = [name for name in self.order if pens[name] < self.base]

    def chrome_pen(self, name):
        return self.base <= self.values[name] < self.base + self.count


def paeth(a, b, c):
    p = a + b - c
    pa = abs(p - a)
    pb = abs(p - b)
    pc = abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    if pb <= pc:
        return b
    return c


def read_png_image(path):
    try:
        data = Path(path).read_bytes()
    except OSError as error:
        fail(f"{path}: {error.strerror}")
    if not data.startswith(PNG_SIGNATURE):
        fail(f"{path}: not a PNG")
    position = len(PNG_SIGNATURE)
    header = None
    palette = None
    transparency = None
    compressed = b""
    ended = False
    while position < len(data):
        if position + 12 > len(data):
            fail(f"{path}: truncated chunk")
        length = struct.unpack(">I", data[position:position + 4])[0]
        kind = data[position + 4:position + 8]
        body = data[position + 8:position + 8 + length]
        if position + 12 + length > len(data):
            fail(f"{path}: truncated chunk")
        crc = struct.unpack(">I", data[position + 8 + length:position + 12 + length])[0]
        if zlib.crc32(kind + body) & 0xFFFFFFFF != crc:
            fail(f"{path}: bad CRC in {kind.decode('latin-1')}")
        position += 12 + length
        if kind == b"IHDR":
            if length != 13:
                fail(f"{path}: bad IHDR")
            header = struct.unpack(">IIBBBBB", body)
        elif kind == b"PLTE":
            palette = body
        elif kind == b"tRNS":
            transparency = body
        elif kind == b"IDAT":
            compressed += body
        elif kind == b"IEND":
            ended = True
            break
    if header is None or palette is None or not ended:
        fail(f"{path}: missing IHDR, PLTE or IEND")
    width, height, depth, colour, compression, filter_method, interlace = header
    if depth != 8 or colour != 3 or compression != 0 or filter_method != 0 or interlace != 0:
        fail(f"{path}: needs colour type 3, bit depth 8, not interlaced")
    if width == 0 or height == 0 or width > 0xFFFF or height > 0xFFFF:
        fail(f"{path}: bad size {width}x{height}")
    if len(palette) == 0 or len(palette) % 3 != 0 or len(palette) > 768:
        fail(f"{path}: bad PLTE")
    colours = len(palette) // 3
    entries = [(palette[i * 3], palette[i * 3 + 1], palette[i * 3 + 2]) for i in range(colours)]
    alpha = [255] * colours
    for i in range(min(len(transparency or b""), colours)):
        alpha[i] = transparency[i]
    try:
        raw = zlib.decompress(compressed)
    except zlib.error as error:
        fail(f"{path}: {error}")
    if len(raw) != height * (1 + width):
        fail(f"{path}: decompressed size {len(raw)} is not {height * (1 + width)}")
    rows = []
    previous = bytearray(width)
    position = 0
    for y in range(height):
        filter_type = raw[position]
        position += 1
        row = bytearray(raw[position:position + width])
        position += width
        for i in range(width):
            left = row[i - 1] if i > 0 else 0
            above = previous[i]
            corner = previous[i - 1] if i > 0 else 0
            if filter_type == 0:
                value = row[i]
            elif filter_type == 1:
                value = row[i] + left
            elif filter_type == 2:
                value = row[i] + above
            elif filter_type == 3:
                value = row[i] + (left + above) // 2
            elif filter_type == 4:
                value = row[i] + paeth(left, above, corner)
            else:
                fail(f"{path}: row {y} has filter {filter_type}")
            row[i] = value & 0xFF
            if row[i] >= colours:
                fail(f"{path}: row {y} column {i} uses palette index {row[i]}")
        rows.append(row)
        previous = row
    return rows, entries, alpha


def read_png(path):
    return read_png_image(path)[0]


def load_toolbar(folder):
    toolbar = folder / "toolbar"
    if not toolbar.exists():
        return None
    if not toolbar.is_dir():
        fail(f"{toolbar}: not a folder")
    names = sorted(p.name for p in toolbar.iterdir() if not p.name.startswith("."))
    if names != sorted(f"{name}.png" for name in TOOLBAR_ICONS):
        fail(f"{toolbar}: needs exactly the icons {', '.join(TOOLBAR_ICONS)}")
    icons = []
    for name in TOOLBAR_ICONS:
        path = toolbar / f"{name}.png"
        rows, palette, alpha = read_png_image(path)
        if len(rows) != TOOLBAR_SIDE or any(len(row) != TOOLBAR_SIDE for row in rows):
            fail(f"{path}: needs {TOOLBAR_SIDE}x{TOOLBAR_SIDE} pixels")
        icons.append([(alpha[pixel] << 24) | (palette[pixel][0] << 16) |
                      (palette[pixel][1] << 8) | palette[pixel][2]
                      for row in rows for pixel in row])
    return icons


def parse_colour(path, what, text):
    if not isinstance(text, str) or not COLOUR.match(text):
        fail(f"{path}: {what} needs #rrggbb")
    return int(text[1:], 16)


def parse_colours(path, where, value, allowed):
    if not isinstance(value, dict):
        fail(f"{path}: {where} needs an object")
    colours = {}
    for name, text in value.items():
        if name not in allowed:
            fail(f"{path}: {where}: unknown colour {name}")
        colours[name] = parse_colour(path, f"{where}.{name}", text)
    return colours


def parse_element(path, folder, name, raw, skin_element):
    # One entry of an elements object. A skin gives all four keys, and may
    # give strip; a theme gives image and takes the rest from the skin's
    # element, strip included.
    if not IDENTIFIER.match(name):
        fail(f"{path}: element {name!r} is not a C++ name")
    check_name(path, "element", name, GENERATED_ELEMENTS)
    if not isinstance(raw, dict):
        fail(f"{path}: {name} needs an object")
    check_keys(path, f"{name} has ", raw, ELEMENT_KEYS if skin_element else SKIN_ELEMENT_KEYS)
    image = raw.get("image")
    if not isinstance(image, str) or Path(image).name != image or not image.endswith(".png"):
        fail(f"{path}: {name} needs a plain .png image name")
    slice_box = raw.get("slice", skin_element["slice"] if skin_element else None)
    if (not isinstance(slice_box, list) or len(slice_box) != 4 or
            not all(type(v) is int and 0 <= v <= 0xFF for v in slice_box)):
        fail(f"{path}: {name} needs a slice of four byte-sized counts")
    minimum = raw.get("min", skin_element["min"] if skin_element else None)
    if (not isinstance(minimum, list) or len(minimum) != 2 or
            not all(type(v) is int and 1 <= v <= 0xFFFF for v in minimum)):
        fail(f"{path}: {name} needs a min of two sizes")
    small = raw.get("small", skin_element["small"] if skin_element else None)
    if small is not None and not isinstance(small, str):
        fail(f"{path}: {name} has a non-string small")
    strip = raw.get("strip", False)
    if skin_element is not None:
        strip = skin_element["strip"]
    if type(strip) is not bool:
        fail(f"{path}: {name} needs a strip of true or false")
    return {
        "name": name,
        "strip": strip,
        "image": Path(folder) / image,
        "slice": list(slice_box),
        "min": list(minimum),
        "small": small,
        "rows": [],
        "small_element": None,
        "small_pen": 0,
        "origin": "skin",
    }


def load_picture(path, element, pens):
    rows = read_png(element["image"])
    name = element["name"]
    caller = 1 + pens.count
    last_role = caller + CALLER_PENS - 1
    if element["strip"]:
        # Painters read the pixels of a strip as chrome pens, so none may
        # leave the screen alone (0) or name a caller pen.
        for row in rows:
            for value in row:
                if not 1 <= value <= pens.count:
                    fail(f"{element['image']}: {name} uses palette index {value}, "
                         f"outside 1 to {pens.count}, the chrome pens a strip may use")
    for row in rows:
        for value in row:
            if value > last_role:
                fail(f"{element['image']}: {name} uses palette index {value}, "
                     f"above {last_role}")
    left, top, right, bottom = element["slice"]
    if left + right >= len(rows[0]) or top + bottom >= len(rows):
        fail(f"{path}: {name}'s slice leaves no middle")
    element["rows"] = rows


def resolve_small(path, elements, pens):
    for name, element in elements.items():
        small = element["small"]
        element["small_element"] = None
        element["small_pen"] = 0
        if small is None:
            continue
        if small.startswith("outline:"):
            pen_name = small[len("outline:"):]
            if pen_name not in pens.values:
                fail(f"{path}: {name} outlines unknown pen {pen_name}")
            if not pens.chrome_pen(pen_name):
                fail(f"{path}: {name} outlines {pen_name}, which is not a chrome pen")
            element["small_pen"] = pens.values[pen_name]
        elif small in elements:
            element["small_element"] = small
        else:
            fail(f"{path}: {name} names missing small element {small}")
    # A cycle through small elements would never end.
    for start in elements:
        seen = set()
        name = start
        while name is not None:
            if name in seen:
                fail(f"{path}: small elements of {start} form a cycle")
            seen.add(name)
            name = elements[name]["small_element"]


class Skin:
    pass


def load_skin(folder, pens, loaded):
    path = folder / "skin.json"
    name = folder.name
    if not FOLDER.match(name):
        fail(f"{folder}: skin folder name must be lower case letters, digits and _")
    check_name(folder, "skin folder name", name, GENERATED_SKINS)
    manifest = load_json(path)
    check_keys(path, "", manifest, SKIN_KEYS)
    skin = Skin()
    skin.name = name
    skin.folder = folder
    enum = manifest.get("enum")
    if not isinstance(enum, str) or not IDENTIFIER.match(enum):
        fail(f"{path}: enum needs a C++ name")
    check_name(path, "enum", enum, ())
    skin.enum = enum
    follow = manifest.get("follow")
    if (not isinstance(follow, list) or not follow or
            not all(isinstance(v, str) and v in FOLLOW_MODES for v in follow) or
            len(set(follow)) != len(follow)):
        fail(f"{path}: follow needs a list of {FOLLOW_MODES}, without repeats")
    skin.follow = follow
    monitor = manifest.get("monitor")
    if (not isinstance(monitor, list) or
            not all(isinstance(v, str) and v in MONITOR_KEYS for v in monitor) or
            len(set(monitor)) != len(monitor)):
        fail(f"{path}: monitor needs a list of {MONITOR_KEYS}, without repeats")
    skin.monitor = monitor
    raw_elements = manifest.get("elements")
    if not isinstance(raw_elements, dict):
        fail(f"{path}: needs an elements object")
    elements = {}
    for element_name, raw in raw_elements.items():
        element = parse_element(path, folder, element_name, raw, None)
        elements[element_name] = element
    resolve_small(path, elements, pens)
    for element in elements.values():
        load_picture(path, element, pens)
    skin.elements = elements
    skin.toolbar = load_toolbar(folder)
    for other in loaded:
        if other.enum.lower() == skin.enum.lower():
            fail(f"{path}: enum {enum} is used by skin {other.name} too, "
                 f"as {other.enum}; names that differ only by case clash")
    return skin


def load_skins(root, pens):
    root = Path(root)
    if not root.is_dir():
        fail(f"{root}: no such folder")
    skins = {}
    for folder in sorted(p for p in root.iterdir() if p.is_dir() and not p.name.startswith(".")):
        if not (folder / "skin.json").is_file():
            fail(f"{folder}: no skin.json")
        skin = load_skin(folder, pens, list(skins.values()))
        skins[skin.name] = skin
    if not skins:
        fail(f"{root}: no skins")
    return skins


def load_defaults(path, pens):
    manifest = load_json(path)
    check_keys(path, "", manifest, {"drawinfo", "menu"})
    result = {}
    for key, names in (("drawinfo", DRAWINFO_PENS), ("menu", MENU_PENS)):
        if key not in manifest:
            fail(f"{path}: needs a {key} object")
        colours = parse_colours(path, key, manifest[key], set(names))
        missing = [name for name in names if name not in colours]
        if missing:
            fail(f"{path}: {key} lacks {missing}")
        result[key] = [colours[name] for name in names]
    return result


class Theme:
    pass


def load_theme(folder, root_index):
    # The theme as written: nothing inherited yet.
    path = folder / "theme.json"
    name = folder.name
    if not FOLDER.match(name):
        fail(f"{folder}: theme folder name must match ^[a-z][a-z0-9_]*$")
    check_name(folder, "theme folder name", name, GENERATED_FOLDERS)
    manifest = load_json(path)
    check_keys(path, "", manifest, THEME_KEYS)
    theme = Theme()
    theme.name = name
    theme.folder = folder
    theme.path = path
    theme.raw = manifest
    theme.root_index = root_index
    shown = manifest.get("name")
    if not isinstance(shown, str) or not 1 <= len(shown) <= NAME_LENGTH:
        fail(f"{path}: name needs a string of 1 to {NAME_LENGTH} characters")
    for char in shown:
        if not (0x20 <= ord(char) <= 0x7E or 0xA0 <= ord(char) <= 0xFF):
            fail(f"{path}: name has {char!r}, not printable ASCII or Latin-1")
    theme.shown = shown
    prefs = manifest.get("prefs", name)
    if not isinstance(prefs, str) or not PREFS_NAME.match(prefs):
        fail(f"{path}: prefs {prefs!r} does not match {PREFS_NAME.pattern}")
    theme.prefs = prefs
    aliases = manifest.get("aliases", [])
    if not isinstance(aliases, list):
        fail(f"{path}: aliases needs a list")
    for alias in aliases:
        if not isinstance(alias, str) or not PREFS_NAME.match(alias):
            fail(f"{path}: alias {alias!r} does not match {PREFS_NAME.pattern}")
    theme.aliases = list(aliases)
    first = name[:1].upper() + name[1:]
    enum = manifest.get("enum", first)
    if not isinstance(enum, str) or not IDENTIFIER.match(enum):
        fail(f"{path}: enum needs a C++ name")
    check_name(path, "enum", enum, ())
    theme.enum = enum
    order = manifest.get("order", 1000)
    if type(order) is not int or not 0 <= order <= 9999:
        fail(f"{path}: order needs an integer from 0 to 9999")
    theme.order = order
    default = manifest.get("default", False)
    if type(default) is not bool:
        fail(f"{path}: default needs true or false")
    theme.default = default
    for key in ("skin", "base", "follow"):
        if key in manifest and not isinstance(manifest[key], str):
            fail(f"{path}: {key} needs a string")
    theme.skin_name = manifest.get("skin")
    theme.base_name = manifest.get("base")
    theme.follow_name = manifest.get("follow")
    for key in ("colors", "monitor", "elements"):
        if key in manifest and not isinstance(manifest[key], dict):
            fail(f"{path}: {key} needs an object")
    return theme


def discover(roots):
    themes = {}
    for index, root in enumerate(roots):
        root = Path(root)
        if not root.is_dir():
            fail(f"{root}: no such folder")
        for folder in sorted(p for p in root.iterdir() if p.is_dir() and not p.name.startswith(".")):
            if not (folder / "theme.json").is_file():
                fail(f"{folder}: no theme.json")
            if folder.name in themes:
                fail(f"{folder}: duplicate theme {folder.name}, also in "
                     f"{themes[folder.name].folder}")
            themes[folder.name] = load_theme(folder, index)
    if not themes:
        fail(f"{', '.join(str(r) for r in roots)}: no themes")
    if len(themes) > MAX_THEMES:
        fail(f"{roots[0]}: {len(themes)} themes, at most {MAX_THEMES} fit an id")
    return themes


def resolve(themes, skins, pens):
    # Base chains first, then each theme's skin, follow mode, colours,
    # monitor colours and pictures.
    done = {}

    def effective(theme, chain):
        if theme.name in done:
            return
        if theme.name in chain:
            cycle = " -> ".join(chain[chain.index(theme.name):] + [theme.name])
            fail(f"{theme.path}: base cycle {cycle}")
        base = None
        if theme.base_name is not None:
            if theme.base_name not in themes:
                fail(f"{theme.path}: base {theme.base_name!r} is not a theme")
            base = themes[theme.base_name]
            effective(base, chain + [theme.name])
        theme.base = base
        skin_name = theme.skin_name
        if skin_name is None and base is not None:
            skin_name = base.skin.name
        if skin_name is None:
            fail(f"{theme.path}: needs a skin or a base")
        if skin_name not in skins:
            fail(f"{theme.path}: skin {skin_name!r} is not one of {sorted(skins)}")
        theme.skin = skins[skin_name]
        follow = theme.follow_name
        if follow is None:
            follow = theme.skin.follow[0]
        if follow not in theme.skin.follow:
            fail(f"{theme.path}: follow {follow!r} is not one of {theme.skin.follow} "
                 f"of skin {theme.skin.name}")
        theme.follow = follow
        resolve_colours(theme, pens, base)
        resolve_monitor(theme, base)
        resolve_elements(theme, pens, base)
        done[theme.name] = theme

    for theme in themes.values():
        effective(theme, [])


def resolve_colours(theme, pens, base):
    own = parse_colours(theme.path, "colors", theme.raw.get("colors", {}), set(pens.order))
    if theme.follow == "pens":
        for name in own:
            if name in pens.screen:
                fail(f"{theme.path}: colors.{name} has no effect with follow pens")
    merged = dict(base.colours) if base is not None else {}
    merged.update(own)
    if theme.follow == "pens":
        for name in pens.screen:
            merged.pop(name, None)
        required = pens.window
    else:
        required = pens.order
    missing = [name for name in required if name not in merged]
    if missing:
        fail(f"{theme.path}: colors lacks {missing}")
    theme.colours = merged


def resolve_monitor(theme, base):
    wanted = theme.skin.monitor
    raw = theme.raw.get("monitor", {})
    for key in raw:
        if key not in wanted:
            fail(f"{theme.path}: monitor.{key} is not a monitor colour of skin "
                 f"{theme.skin.name} ({wanted})")
    own = {key: parse_colour(theme.path, f"monitor.{key}", text) for key, text in raw.items()}
    merged = {}
    if base is not None:
        merged.update({k: v for k, v in base.monitor.items() if k in wanted})
    merged.update(own)
    missing = [key for key in wanted if key not in merged]
    if missing:
        fail(f"{theme.path}: monitor lacks {missing}")
    theme.monitor = merged


def merged_elements(theme):
    # The skin's elements with the theme's overrides in place. Elements whose
    # small chain reaches an override are copies that share the skin's pixels.
    elements = {}
    for name, element in theme.skin.elements.items():
        elements[name] = dict(element)
    for name, element in theme.overrides.items():
        elements[name] = dict(element)
        elements[name]["origin"] = "own"
    return elements


def resolve_elements(theme, pens, base):
    skin = theme.skin
    raw = theme.raw.get("elements", {})
    overrides = {}
    if base is not None and base.skin is skin:
        overrides.update(base.overrides)
    for name, entry in raw.items():
        if name not in skin.elements:
            fail(f"{theme.path}: element {name} is not one of skin {skin.name}")
        element = parse_element(theme.path, theme.folder, name, entry, skin.elements[name])
        load_picture(theme.path, element, pens)
        reference = skin.elements[name]["rows"]
        if len(element["rows"]) != len(reference) or len(element["rows"][0]) != len(reference[0]):
            fail(f"{element['image']}: {name} is {len(element['rows'][0])}x"
                 f"{len(element['rows'])}, skin {skin.name} has "
                 f"{len(reference[0])}x{len(reference)}")
        overrides[name] = element
    theme.overrides = overrides
    elements = merged_elements(theme)
    resolve_small(theme.path, elements, pens)
    # Mark the copies: elements not overridden that reach an override.
    for name, element in elements.items():
        if element["origin"] == "own":
            continue
        step = element["small_element"]
        while step is not None:
            if elements[step]["origin"] == "own":
                element["origin"] = "copy"
                break
            step = elements[step]["small_element"]
    theme.elements = elements


def luma(colour):
    return (((colour >> 16) & 0xFF) * 299 + ((colour >> 8) & 0xFF) * 587 +
            (colour & 0xFF) * 114) // 1000


def warnings(theme, pens):
    if theme.follow != "fixed":
        return []
    result = []
    for ink, bar in (("kTitleActive", "kActiveBar"), ("kTitleInactive", "kInactiveBar")):
        bars = [theme.colours[name] for name in theme.colours if name.startswith(bar)]
        if not bars:
            continue
        average = sum(luma(c) for c in bars) // len(bars)
        if abs(luma(theme.colours[ink]) - average) < 96:
            result.append(f"mktheme: {theme.path}: warning: {ink} is close to its bar "
                          f"in brightness and follow fixed skips the legibility rules")
    return result


def order_themes(themes):
    defaults = [t for t in themes.values() if t.default]
    if len(defaults) != 1:
        names = ", ".join(t.name for t in defaults) or "none"
        where = defaults[1].path if len(defaults) > 1 else next(iter(themes.values())).path
        fail(f"{where}: exactly one theme needs default true, found {len(defaults)} ({names})")
    ordered_themes = [defaults[0]]
    ordered_themes += sorted((t for t in themes.values() if not t.default),
                             key=lambda t: (t.order, t.name))
    for index, theme in enumerate(ordered_themes):
        theme.id = index
    seen_prefs = {}
    seen_enum = {}
    for theme in ordered_themes:
        for name in [theme.prefs] + theme.aliases:
            key = name.lower()
            if key in seen_prefs:
                fail(f"{theme.path}: prefs name {name!r} is used by theme "
                     f"{seen_prefs[key]} too")
            seen_prefs[key] = theme.name
        key = theme.enum.lower()
        if key in seen_enum:
            other = seen_enum[key]
            how = "" if other.enum == theme.enum else (
                f", as {other.enum}; names that differ only by case clash")
            fail(f"{theme.path}: enum {theme.enum} is used by theme {other.name} too{how}")
        seen_enum[key] = theme
    return ordered_themes


def ordered(elements, names):
    # The elements of names, small elements before the ones that point at them.
    order = []
    state = {}

    def visit(name):
        if state.get(name) == 2:
            return
        state[name] = 1
        small = elements[name]["small_element"]
        if small is not None and small in names:
            visit(small)
        state[name] = 2
        order.append(name)

    for name in sorted(names):
        visit(name)
    return order


def array_name(name):
    return "k" + "".join(part[:1].upper() + part[1:] for part in name.split("_")) + "Pixels"


def nine_slice(element, small, small_pen, pixels):
    left, top, right, bottom = element["slice"]
    width = len(element["rows"][0])
    height = len(element["rows"])
    min_width, min_height = element["min"]
    return (f"{pixels}, {width}, {height}, {left}, {top}, {right}, {bottom}, "
            f"{min_width}, {min_height}, {small}, {small_pen}")


def pixel_lines(name, rows):
    lines = ["", f"inline constexpr u8 {array_name(name)}[] = {{"]
    for row in rows:
        lines.append("    " + ", ".join(str(value) for value in row) + ",")
    lines.append("};")
    return lines


def check_array_names(owner, names, objects=()):
    # The arrays of names and the NineSlice objects of objects share one
    # namespace, and no array may take the name of an object.
    seen = {}
    for name in sorted(names):
        candidate = array_name(name)
        if candidate in seen:
            fail(f"{owner}: {name} and {seen[candidate]} share the array {candidate}")
        seen[candidate] = name
    for name in sorted(set(objects) | set(names)):
        if name in seen:
            fail(f"{owner}: element {name} has the name of the array of {seen[name]}")


def header(skins, pens):
    caller = 1 + pens.count
    lines = [
        "// Generated by tools/mktheme.py from themes/*/theme.json. Do not edit.",
        "//",
        "// A palette index is a role: 0 leaves the pixel untouched and 1 + n is",
        "// the chrome pen kChromeBase + n of chrome_palette.hpp, whose kChromeBase",
        f"// is {pens.base}; indexes {caller} to {caller + CALLER_PENS - 1} are",
        "// the caller pens, 0 leaving the pixel untouched.",
        "",
        "#pragma once",
        "",
        '// Include libs/chrome/nine_slice.hpp before this header.',
        "",
        "namespace hombre::chrome::skins {",
    ]
    for skin in sorted(skins.values(), key=lambda s: s.name):
        elements = skin.elements
        if not elements:
            continue
        check_array_names(skin.name, elements)
        lines.append("")
        lines.append(f"namespace {skin.name} {{")
        for name in sorted(elements):
            lines += pixel_lines(name, elements[name]["rows"])
        lines.append("")
        for name in ordered(elements, set(elements)):
            element = elements[name]
            if element["small_element"] is not None:
                small = f"&{element['small_element']}"
                small_pen = 0
            else:
                small = "nullptr"
                small_pen = element["small_pen"]
            lines.append(f"inline constexpr NineSlice {name}{{"
                         f"{nine_slice(element, small, small_pen, array_name(name))}}};")
        lines.append("")
        lines.append(f"}}  // namespace {skin.name}")
    lines.append("")
    lines.append("}  // namespace hombre::chrome::skins")
    lines.append("")
    return "\n".join(lines)


def toolbar_header(skins):
    lines = [
        "// Generated by tools/mktheme.py from skins/*/toolbar/*.png. Do not edit.",
        "//",
        "// The drawer toolbar's icons of each skin that has them: 16 by 16",
        "// pixels of 0xAARRGGBB, row by row, in the order of kNames.",
        "",
        "#pragma once",
        "",
        "// Include libs/chrome_theme.hpp before this header.",
        "",
        "namespace hombre::chrome::toolbar_icons {",
        "",
        "inline constexpr u32 kSide = 16;",
        f"inline constexpr u32 kIconCount = {len(TOOLBAR_ICONS)};",
        "inline constexpr const char* kNames[kIconCount] = {",
    ]
    for name in TOOLBAR_ICONS:
        lines.append(f'    "{name}",')
    lines.append("};")
    with_toolbar = sorted((s for s in skins.values() if s.toolbar is not None),
                          key=lambda s: s.name)
    for skin in with_toolbar:
        lines.append("")
        lines.append(f"namespace {skin.name} {{")
        lines.append("inline constexpr u32 kIcons[kIconCount][kSide * kSide] = {")
        for name, pixels in zip(TOOLBAR_ICONS, skin.toolbar):
            lines.append(f"    {{  // {name}")
            for start in range(0, len(pixels), 8):
                chunk = pixels[start:start + 8]
                lines.append("        " + " ".join(f"0x{v:08X}u," for v in chunk))
            lines.append("    },")
        lines.append("};")
        lines.append(f"}}  // namespace {skin.name}")
    lines.append("")
    lines.append("struct Set {")
    lines.append("    Skin skin;")
    lines.append("    const u32 (*icons)[kSide * kSide];")
    lines.append("};")
    lines.append("inline constexpr Set kSets[] = {")
    if with_toolbar:
        for skin in with_toolbar:
            lines.append(f"    {{Skin::{skin.enum}, {skin.name}::kIcons}},")
    else:
        lines.append("    {Skin::Classic, nullptr},")
    lines.append("};")
    lines.append(f"inline constexpr u32 kSetCount = {len(with_toolbar)};")
    lines.append("")
    lines.append("}  // namespace hombre::chrome::toolbar_icons")
    lines.append("")
    return "\n".join(lines)


def struct_name(skin):
    return skin.name[:1].upper() + skin.name[1:] + "Pictures"


def place_pictures(theme_list):
    # Where each picture of each theme lives. A picture that a skin gives is
    # the skin's; one that a theme overrides, or that reaches an override
    # through its small shapes, is defined once, in the first theme that has
    # it, and every other theme with the same picture points there. A theme
    # that inherits overrides from its base so shares the base's arrays.
    # Themes of one skin get the same picture set number when every picture
    # of the skin is the same.
    arrays = {}
    objects = {}
    sets = {}
    for theme in theme_list:
        skin = theme.skin
        namespace = f"overrides::{theme.name}"
        theme.places = {}
        theme.pixel_defs = []
        theme.object_defs = []
        need = {n for n, e in theme.elements.items() if e["origin"] != "skin"}
        own = {n for n in need if theme.elements[n]["origin"] == "own"}
        check_array_names(theme.name, own, need)

        def place_of(name):
            return theme.places.get(name, (f"skins::{skin.name}", name))

        for name in ordered(theme.elements, need):
            element = theme.elements[name]
            if element["origin"] == "own":
                rows = tuple(tuple(row) for row in element["rows"])
                if rows not in arrays:
                    arrays[rows] = (namespace, array_name(name))
                    theme.pixel_defs.append((name, element["rows"]))
                pixels = arrays[rows]
            else:
                pixels = (f"skins::{skin.name}", array_name(name))
            small = None
            if element["small_element"] is not None:
                small = place_of(element["small_element"])
            signature = (skin.name, name, pixels, tuple(element["slice"]),
                         tuple(element["min"]), small, element["small_pen"])
            if signature not in objects:
                objects[signature] = (namespace, name)
                theme.object_defs.append((name, element, pixels, small))
            theme.places[name] = objects[signature]
        key = (skin.name, tuple(place_of(name) for name in skin.elements))
        theme.picture_set = sets.setdefault(key, len(sets))
    if len(sets) > 0xFF:
        fail(f"{len(sets)} picture sets, at most 255 fit a ThemeInfo")


def qualified(place, namespace):
    where, name = place
    return name if where == namespace else f"{where}::{name}"


def picture_header(skins, theme_list):
    # The skins' pictures under their own name, the pictures each theme adds
    # to them and the picture set of every theme.
    lines = [
        "",
        "// The pictures of each theme: its skin's pictures with the theme's",
        "// overrides in place of the ones they replace.",
    ]
    drawn = [s for s in sorted(skins.values(), key=lambda s: s.name) if s.elements]
    for theme in theme_list:
        if not theme.object_defs:
            continue
        namespace = f"overrides::{theme.name}"
        lines.append("")
        lines.append(f"namespace hombre::chrome::{namespace} {{")
        for name, rows in theme.pixel_defs:
            lines += pixel_lines(name, rows)
        lines.append("")
        for name, element, pixels, small in theme.object_defs:
            if small is not None:
                small_text = f"&{qualified(small, namespace)}"
                small_pen = 0
            else:
                small_text = "nullptr"
                small_pen = element["small_pen"]
            lines.append(f"inline constexpr NineSlice {name}{{"
                         f"{nine_slice(element, small_text, small_pen, qualified(pixels, namespace))}}};")
        lines.append("")
        lines.append(f"}}  // namespace hombre::chrome::{namespace}")
    lines.append("")
    lines.append("namespace hombre::chrome {")
    lines.append("")
    for skin in drawn:
        lines.append(f"struct {struct_name(skin)} {{")
        for name in skin.elements:
            lines.append(f"    const NineSlice& {name};")
        lines.append("};")
        lines.append("")
    lines.append("struct ThemePictures {")
    for skin in drawn:
        lines.append(f"    {struct_name(skin)} {skin.name};")
    lines.append("};")
    lines.append("")
    lines.append(f"constexpr u32 kThemePictureCount = {len(theme_list)};")
    lines.append("")
    lines.append("// By theme id.")
    lines.append("inline constexpr ThemePictures kThemePictures[] = {")
    for theme in theme_list:
        lines.append(f"    {{  // {theme.name}")
        for skin in drawn:
            lines.append("        {")
            for name in skin.elements:
                if theme.skin is skin and name in theme.places:
                    place = theme.places[name]
                else:
                    place = (f"skins::{skin.name}", name)
                lines.append(f"            {qualified(place, '')},")
            lines.append("        },")
        lines.append("    },")
    lines.append("};")
    lines.append("")
    lines.append("}  // namespace hombre::chrome")
    lines.append("")
    return "\n".join(lines)


def colour_header(defaults, pens, theme_list):
    lines = [
        "// Generated by tools/mktheme.py from themes/*/theme.json. Do not edit.",
        "",
        "#pragma once",
        "",
        '// Include types.hpp before this header.',
        "",
        "// The 3.1 system defaults every colour rule measures the preferences",
        "// against, and the colours of each theme by theme id.",
        "",
        "namespace hombre::chrome::colours {",
        "",
        "inline constexpr u32 kDefaultPenRgb[12] = {",
    ]
    lines += rows_of(defaults["drawinfo"], 6)
    lines.append("};")
    lines.append("inline constexpr u32 kDefaultMenu[4] = {")
    lines += rows_of(defaults["menu"], 4)
    lines.append("};")
    lines.append("")
    lines.append("// Pens kScreenBar0 to kTitleInactive; 0 where follow pens computes the")
    lines.append("// colour.")
    lines.append(f"constexpr u32 kTableCount = {len(theme_list)};")
    lines.append("inline constexpr u32 kTable[][32] = {")
    for theme in theme_list:
        lines.append(f"    {{  // {theme.name}")
        values = [theme.colours.get(name, 0) for name in pens.order]
        lines += ["    " + row for row in rows_of(values, 8)]
        lines.append("    },")
    lines.append("};")
    lines.append("")
    lines.append("struct Monitor {")
    lines.append("    u32 " + ", ".join(MONITOR_KEYS) + ";")
    lines.append("};")
    lines.append("")
    lines.append("inline constexpr Monitor kMonitor[] = {")
    for theme in theme_list:
        values = ", ".join(f"0x{theme.monitor.get(key, 0):06X}u" for key in MONITOR_KEYS)
        lines.append(f"    {{{values}}},  // {theme.name}")
    lines.append("};")
    lines.append("")
    lines.append("}  // namespace hombre::chrome::colours")
    lines.append("")
    return "\n".join(lines)


def rows_of(values, per_row):
    rows = []
    for start in range(0, len(values), per_row):
        chunk = values[start:start + per_row]
        rows.append("    " + ", ".join(f"0x{v:06X}u" for v in chunk) + ",")
    return rows


def c_string(text):
    out = []
    for char in text:
        code = ord(char)
        if char in '"\\':
            out.append("\\" + char)
        elif char == "\n":
            out.append("\\n")
        elif code < 0x80:
            out.append(char)
        else:
            out.append(f"\\{code:03o}")
    return '"' + "".join(out) + '"'


def list_header(theme_list):
    lines = [
        GENERATED,
        "",
        "#pragma once",
        "",
        "// Include libs/chrome_theme.hpp, not this header.",
        "",
        "namespace hombre::chrome {",
        "",
        "enum class Theme : u8 {",
    ]
    for theme in theme_list:
        lines.append(f"    {theme.enum} = {theme.id},")
    lines.append("};")
    lines.append("")
    lines.append(f"constexpr u32 kThemeCount = {len(theme_list)};")
    lines.append(f"constexpr Theme kDefaultTheme = Theme::{theme_list[0].enum};")
    lines.append("")
    lines.append("// The skin, the follow mode and the number of the picture set of each")
    lines.append("// theme; themes of one skin with the same number draw the same pictures.")
    lines.append("inline constexpr ThemeInfo kThemeInfo[kThemeCount] = {")
    for theme in theme_list:
        lines.append(f"    {{Skin::{theme.skin.enum}, Follow::{FOLLOW_ENUM[theme.follow]}, "
                     f"{theme.picture_set}}},  // {theme.name}")
    lines.append("};")
    lines.append("")
    lines.append("}  // namespace hombre::chrome")
    lines.append("")
    return "\n".join(lines)


def names_header(theme_list):
    def block(label, values):
        out = [f"inline constexpr const char* {label}[chrome::kThemeCount] = {{"]
        out += [f"    {value}," for value in values]
        out.append("};")
        return out

    lines = [
        GENERATED,
        "",
        "#pragma once",
        "",
        "// Include libs/chrome_theme.hpp before this header.",
        "",
        "namespace hombre::theme_names {",
        "",
        "// The name shown under a theme's preview.",
    ]
    lines += block("kShown", [c_string(t.shown) for t in theme_list])
    lines.append("")
    lines.append("// The name after theme= in monitor.prefs.")
    lines += block("kPrefs", [c_string(t.prefs) for t in theme_list])
    lines.append("")
    lines.append("// The whole line of monitor.prefs.")
    lines += block("kLine", [c_string(f"theme={t.prefs}\n") for t in theme_list])
    lines.append("")
    lines.append("// Other names read from monitor.prefs. A null name ends the list.")
    lines.append("struct Alias {")
    lines.append("    const char* name;")
    lines.append("    u8 theme;")
    lines.append("};")
    lines.append("inline constexpr Alias kAliases[] = {")
    for theme in theme_list:
        for alias in theme.aliases:
            lines.append(f"    {{{c_string(alias)}, {theme.id}}},")
    lines.append("    {nullptr, 0},")
    lines.append("};")
    lines.append("")
    lines.append("// A prefs line keeps 31 characters after the spaces are dropped, so a")
    lines.append("// prefs name has room for 25; the shown name has room under a preview.")
    lines.append("constexpr bool fits(const char* name, unsigned limit) {")
    lines.append("    unsigned length = 0;")
    lines.append("    while (name[length] != '\\0') {")
    lines.append("        ++length;")
    lines.append("    }")
    lines.append("    return length >= 1 && length <= limit;")
    lines.append("}")
    lines.append("constexpr bool all_fit(const char* const (&names)[chrome::kThemeCount],")
    lines.append("                       unsigned limit) {")
    lines.append("    for (const char* name : names) {")
    lines.append("        if (!fits(name, limit)) {")
    lines.append("            return false;")
    lines.append("        }")
    lines.append("    }")
    lines.append("    return true;")
    lines.append("}")
    lines.append("static_assert(all_fit(kShown, %d));" % NAME_LENGTH)
    lines.append("static_assert(all_fit(kPrefs, 25));")
    lines.append("")
    lines.append("}  // namespace hombre::theme_names")
    lines.append("")
    return "\n".join(lines)


def write_if_changed(path, text):
    path = Path(path)
    try:
        if path.read_text(encoding="utf-8") == text:
            return False
    except (OSError, UnicodeDecodeError):
        pass
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")
    return True


def build(arguments):
    pens = Pens(arguments.pens)
    skins = load_skins(arguments.skins, pens)
    defaults = load_defaults(arguments.defaults, pens)
    themes = discover(arguments.themes)
    resolve(themes, skins, pens)
    theme_list = order_themes(themes)
    place_pictures(theme_list)
    notes = []
    for theme in theme_list:
        notes += warnings(theme, pens)
    outputs = {
        arguments.out: header(skins, pens) + picture_header(skins, theme_list),
        arguments.colours: colour_header(defaults, pens, theme_list),
        arguments.list: list_header(theme_list),
        arguments.names: names_header(theme_list),
        arguments.toolbar: toolbar_header(skins),
    }
    return outputs, notes


def parse_arguments(argv):
    def relative(path):
        return os.path.relpath(ROOT / path)

    parser = argparse.ArgumentParser(description="Compile the themes into headers.")
    parser.add_argument("--out", default="build/chrome_themes.hpp")
    parser.add_argument("--colours", default="build/theme_colours.hpp")
    parser.add_argument("--list", default="build/theme_list.hpp")
    parser.add_argument("--names", default="build/theme_names.hpp")
    parser.add_argument("--toolbar", default="build/toolbar_icons.hpp")
    parser.add_argument("--themes", action="append", default=None,
                        help="a folder of theme folders; may be repeated")
    parser.add_argument("--skins", default=relative("skins"))
    parser.add_argument("--defaults", default=relative("themes/defaults.json"))
    parser.add_argument("--pens", default=relative("common/libs/chrome_palette.hpp"),
                        help="the header that names the chrome pens")
    parser.add_argument("--check", action="store_true",
                        help="validate the themes and write nothing")
    arguments = parser.parse_args(argv)
    if arguments.themes is None:
        arguments.themes = [relative("themes")]
    return arguments


def main(argv=None):
    arguments = parse_arguments(sys.argv[1:] if argv is None else argv)
    try:
        outputs, notes = build(arguments)
        for note in notes:
            print(note, file=sys.stderr)
        if not arguments.check:
            for path, text in outputs.items():
                write_if_changed(path, text)
    except (ThemeError, OSError, struct.error, zlib.error) as error:
        print(f"mktheme: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
