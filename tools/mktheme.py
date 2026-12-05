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

# Compiles themes/*/theme.json and the indexed PNGs it names into one
# header of constexpr nine-slice tables. The PNG palette only keeps the
# pictures viewable; a pixel is a role and its palette index means what
# nine_slice.hpp says it means: 1 + n is a chrome pen, and the four indexes
# 25..28 name caller pens, where 0 leaves the pixel untouched.

import argparse
import json
import re
import struct
import sys
import zlib
from pathlib import Path

PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"
CALLER_PENS = 4
IDENTIFIER = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
PEN_CONSTANT = re.compile(r"constexpr\s+u(?:8|32)\s+(k[A-Za-z0-9_]+)\s*=\s*(\d+)\s*;")


class ThemeError(Exception):
    pass


def fail(message):
    raise ThemeError(message)


def pen_table():
    path = Path("common/libs/chrome_palette.hpp")
    pens = {match.group(1): int(match.group(2))
            for match in PEN_CONSTANT.finditer(path.read_text(encoding="utf-8"))}
    if "kChromeBase" not in pens or "kChromeCount" not in pens:
        fail(f"{path}: no kChromeBase or kChromeCount")
    return pens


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


def read_png(path):
    data = path.read_bytes()
    if not data.startswith(PNG_SIGNATURE):
        fail(f"{path}: not a PNG")
    position = len(PNG_SIGNATURE)
    header = None
    palette = None
    compressed = b""
    ended = False
    while position < len(data):
        if position + 12 > len(data):
            fail(f"{path}: truncated chunk")
        length = struct.unpack(">I", data[position:position + 4])[0]
        kind = data[position + 4:position + 8]
        body = data[position + 8:position + 8 + length]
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
    raw = zlib.decompress(compressed)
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
    return rows


def load_theme(path, pens):
    try:
        manifest = json.loads(path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as error:
        fail(f"{path}: {error}")
    if not isinstance(manifest, dict) or not isinstance(manifest.get("elements"), dict):
        fail(f"{path}: needs an elements object")
    if not manifest["elements"]:
        fail(f"{path}: has no elements")
    elements = {}
    for name, element in manifest["elements"].items():
        if not IDENTIFIER.match(name):
            fail(f"{path}: {name!r} is not a C++ name")
        if not isinstance(element, dict):
            fail(f"{path}: {name} needs an object")
        unknown = set(element) - {"image", "slice", "min", "small"}
        if unknown:
            fail(f"{path}: {name} has unknown keys {sorted(unknown)}")
        image = element.get("image")
        if not isinstance(image, str) or Path(image).name != image or not image.endswith(".png"):
            fail(f"{path}: {name} needs a plain .png image name")
        slice_box = element.get("slice")
        if (not isinstance(slice_box, list) or len(slice_box) != 4 or
                not all(type(v) is int and 0 <= v <= 0xFF for v in slice_box)):
            fail(f"{path}: {name} needs a slice of four byte-sized counts")
        minimum = element.get("min")
        if (not isinstance(minimum, list) or len(minimum) != 2 or
                not all(type(v) is int and 1 <= v <= 0xFFFF for v in minimum)):
            fail(f"{path}: {name} needs a min of two sizes")
        small = element.get("small")
        if small is not None and not isinstance(small, str):
            fail(f"{path}: {name} has a non-string small")
        elements[name] = {
            "image": path.parent / image,
            "slice": slice_box,
            "min": minimum,
            "small": small,
            "rows": [],
            "small_element": None,
            "small_pen": 0,
        }
    for name, element in elements.items():
        small = element["small"]
        if small is None:
            continue
        if small.startswith("outline:"):
            pen_name = small[len("outline:"):]
            if pen_name not in pens:
                fail(f"{path}: {name} outlines unknown pen {pen_name}")
            pen = pens[pen_name]
            if not pens["kChromeBase"] <= pen < pens["kChromeBase"] + pens["kChromeCount"]:
                fail(f"{path}: {name} outlines {pen_name}, which is not a chrome pen")
            element["small_pen"] = pen
        elif small in elements:
            element["small_element"] = small
        else:
            fail(f"{path}: {name} names missing small element {small}")
    caller = 1 + pens["kChromeCount"]
    last_role = caller + CALLER_PENS - 1
    for name, element in elements.items():
        rows = read_png(element["image"])
        if len(rows) > 0xFFFF or len(rows[0]) > 0xFFFF:
            fail(f"{path}: {name}'s picture is too large")
        for row in rows:
            for value in row:
                if value > last_role:
                    fail(f"{path}: {name} uses palette index {value}, above {last_role}")
        left, top, right, bottom = element["slice"]
        if left + right >= len(rows[0]) or top + bottom >= len(rows):
            fail(f"{path}: {name}'s slice leaves no middle")
        element["rows"] = rows
    return elements


def ordered(elements):
    order = []
    state = {}

    def visit(name):
        if state.get(name) == 2:
            return
        if state.get(name) == 1:
            fail(f"{name}: small elements form a cycle")
        state[name] = 1
        if elements[name]["small_element"] is not None:
            visit(elements[name]["small_element"])
        state[name] = 2
        order.append(name)

    for name in sorted(elements):
        visit(name)
    return order


def array_name(name):
    return "k" + "".join(part[:1].upper() + part[1:] for part in name.split("_")) + "Pixels"


def header(themes, pens):
    caller = 1 + pens["kChromeCount"]
    lines = [
        "// Generated by tools/mktheme.py from themes/*/theme.json. Do not edit.",
        "//",
        "// A palette index is a role: 0 leaves the pixel untouched and 1 + n is",
        "// the chrome pen kChromeBase + n of chrome_palette.hpp, whose kChromeBase",
        f"// is {pens['kChromeBase']}; indexes {caller} to {caller + CALLER_PENS - 1} are",
        "// the caller pens, 0 leaving the pixel untouched.",
        "",
        "#pragma once",
        "",
        '// Include libs/nine_slice.hpp before this header.',
        "",
        "namespace hombre::chrome::themes {",
    ]
    for theme, elements in themes:
        order = ordered(elements)
        names = {}
        lines.append("")
        lines.append(f"namespace {theme} {{")
        for name in sorted(elements):
            candidate = array_name(name)
            if candidate in names:
                fail(f"{theme}: {name} and {names[candidate]} share the array {candidate}")
            names[candidate] = name
            rows = elements[name]["rows"]
            lines.append("")
            lines.append(f"constexpr u8 {candidate}[] = {{")
            for row in rows:
                lines.append("    " + ", ".join(str(value) for value in row) + ",")
            lines.append("};")
        lines.append("")
        for name in order:
            element = elements[name]
            left, top, right, bottom = element["slice"]
            width = len(element["rows"][0])
            height = len(element["rows"])
            min_width, min_height = element["min"]
            if element["small_element"] is not None:
                small = f"&{element['small_element']}"
                small_pen = 0
            else:
                small = "nullptr"
                small_pen = element["small_pen"]
            lines.append(
                f"constexpr NineSlice {name}{{{array_name(name)}, {width}, {height}, "
                f"{left}, {top}, {right}, {bottom}, {min_width}, {min_height}, "
                f"{small}, {small_pen}}};")
        lines.append("")
        lines.append(f"}}  // namespace {theme}")
    lines.append("")
    lines.append("}  // namespace hombre::chrome::themes")
    lines.append("")
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", default="build/chrome_themes.hpp")
    parser.add_argument("--themes", default="themes")
    arguments = parser.parse_args()
    try:
        pens = pen_table()
        themes = []
        seen = set()
        for manifest in sorted(Path(arguments.themes).glob("*/theme.json")):
            name = manifest.parent.name
            if not IDENTIFIER.match(name):
                fail(f"{manifest}: {name!r} is not a C++ name")
            if name in seen:
                fail(f"{manifest}: duplicate theme {name}")
            seen.add(name)
            themes.append((name, load_theme(manifest, pens)))
        if not themes:
            fail(f"{arguments.themes}: no */theme.json")
        output = Path(arguments.out)
        output.parent.mkdir(parents=True, exist_ok=True)
        output.write_text(header(themes, pens))
    except (ThemeError, OSError, struct.error, zlib.error) as error:
        print(f"mktheme: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
