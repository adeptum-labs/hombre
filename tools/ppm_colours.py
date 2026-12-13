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
"""Reports whether every colour given occurs in a binary PPM picture.

usage: ppm_colours.py FILE RRGGBB[@X,Y] [RRGGBB[@X,Y] ...]

Reads a P6 PPM with maxval 255, skipping comment lines in its header, and
exits 0 when every RRGGBB occurs in at least one pixel. Otherwise prints
the missing colours and exits 1. A colour with @X,Y must be the one of
that pixel.
"""

import sys
from pathlib import Path

WHITESPACE = b" \t\r\n"


def read_header(data):
    """Returns the width, height and raster offset of a binary PPM."""
    fields = []
    at = 0
    while len(fields) < 4:
        while at < len(data) and (data[at] in WHITESPACE or data[at:at + 1] == b"#"):
            if data[at:at + 1] == b"#":
                while at < len(data) and data[at] not in b"\r\n":
                    at += 1
            else:
                at += 1
        start = at
        while at < len(data) and data[at] not in WHITESPACE and data[at:at + 1] != b"#":
            at += 1
        if start == at:
            raise ValueError("incomplete PPM header")
        fields.append(data[start:at])
    if fields[0] != b"P6":
        raise ValueError("not a binary PPM")
    width = int(fields[1])
    height = int(fields[2])
    if int(fields[3]) != 255:
        raise ValueError("maxval is not 255")
    raster = at + (2 if data[at:at + 2] == b"\r\n" else 1)
    return width, height, raster


def pixels_of(path):
    """Returns the width and the RGB bytes of a binary PPM's raster."""
    data = Path(path).read_bytes()
    width, height, raster = read_header(data)
    return width, data[raster:raster + width * height * 3]


def colour_at(width, pixels, place):
    """Returns the colour of the pixel at "X,Y", empty outside the picture."""
    x, y = (int(part) for part in place.split(","))
    if x < 0 or y < 0 or x >= width:
        return b""
    at = (y * width + x) * 3
    return pixels[at:at + 3]


def main():
    if len(sys.argv) < 3:
        print("usage: ppm_colours.py FILE RRGGBB [RRGGBB ...]", file=sys.stderr)
        return 2
    try:
        width, pixels = pixels_of(sys.argv[1])
        wanted = []
        wrong = []
        for text in sys.argv[2:]:
            colour, _, place = text.partition("@")
            if not place:
                wanted.append(bytes.fromhex(colour))
            elif colour_at(width, pixels, place) != bytes.fromhex(colour):
                wrong.append(text)
    except (OSError, ValueError) as error:
        print(f"ppm_colours: {error}", file=sys.stderr)
        return 2
    missing = set(wanted)
    for at in range(0, len(pixels) - 2, 3):
        pixel = pixels[at:at + 3]
        if pixel in missing:
            missing.discard(pixel)
            if not missing:
                break
    for colour in sorted(missing):
        print(f"{colour.hex().upper()} not found", file=sys.stderr)
    for text in wrong:
        print(f"{text} not found", file=sys.stderr)
    if missing or wrong:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
