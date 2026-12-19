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
"""Counts isolated lit pixels in the rows of a binary PPM picture.

usage: ppm_isolated.py FILE Y0 Y1 MAXIMUM

Reads a P6 PPM with maxval 255 as a host picture whose Amiga pixels are
2x2 host pixels: the top left host pixel of a block is lit when its red,
green and blue sum to more than 300. Counts the lit Amiga pixels in host
rows Y0 up to but not including Y1 that have no lit neighbour above,
below, left or right. Prints one line with the count and exits 0 when it
is no more than MAXIMUM, else 1.
"""

import importlib.util
import sys
from pathlib import Path


def load_ppm_colours():
    """Returns ppm_colours.py beside this file, which -I keeps off the path."""
    spec = importlib.util.spec_from_file_location(
        "ppm_colours", Path(__file__).with_name("ppm_colours.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


pixels_of = load_ppm_colours().pixels_of


def is_lit(width, pixels, x, y, y0):
    at = ((y0 + 2 * y) * width + 2 * x) * 3
    return sum(pixels[at:at + 3]) > 300


def isolated_count(width, pixels, y0, y1):
    across, down = width // 2, (y1 - y0) // 2
    lit = [[is_lit(width, pixels, x, y, y0) for x in range(across)]
           for y in range(down)]

    def neighbours(y, x):
        return ((y > 0 and lit[y - 1][x]) or (y + 1 < down and lit[y + 1][x]) or
                (x > 0 and lit[y][x - 1]) or (x + 1 < across and lit[y][x + 1]))

    return sum(1 for y in range(down) for x in range(across)
               if lit[y][x] and not neighbours(y, x))


def main():
    if len(sys.argv) != 5:
        print("usage: ppm_isolated.py FILE Y0 Y1 MAXIMUM", file=sys.stderr)
        return 2
    path = sys.argv[1]
    try:
        y0, y1, maximum = (int(text) for text in sys.argv[2:])
        width, pixels = pixels_of(path)
    except (OSError, ValueError) as error:
        print(f"ppm_isolated: {error}", file=sys.stderr)
        return 2
    count = isolated_count(width, pixels, y0, y1)
    line = f"ppm_isolated: {path} has {count} isolated pixels"
    if count > maximum:
        print(f"{line}, more than {maximum}", file=sys.stderr)
        return 1
    print(line)
    return 0


if __name__ == "__main__":
    sys.exit(main())
