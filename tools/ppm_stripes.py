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
"""Checks that the rows of a binary PPM picture alternate in two colour pairs.

usage: ppm_stripes.py FILE LINES

Reads a P6 PPM with maxval 255 as a 640 host pixel wide picture whose
Amiga low resolution pixels are 2 host pixels wide. A host row is A when
the pixel at x=100 is red and the one at x=500 is blue, B when the first
is green and the second yellow, and . otherwise. The A and B rows from
the first to the last have to be unbroken and form alternating runs; all
runs but the first and the last have the same length, the host rows per
line, the mode of the lengths, and the runs number from LINES - 4 to
LINES + 4. Prints one line with the number of alternating lines and exits
0, or prints what is wrong with its row number and exits 1.
"""

import importlib.util
import sys
from collections import Counter
from pathlib import Path


def load_ppm_colours():
    """Returns ppm_colours.py beside this file, which -I keeps off the path."""
    spec = importlib.util.spec_from_file_location(
        "ppm_colours", Path(__file__).with_name("ppm_colours.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


pixels_of = load_ppm_colours().pixels_of

LEFT = 100
RIGHT = 500


def pixel_at(width, pixels, x, y):
    at = (y * width + x) * 3
    return pixels[at:at + 3]


def row_class(width, pixels, y):
    left = pixel_at(width, pixels, LEFT, y)
    right = pixel_at(width, pixels, RIGHT, y)
    if (left[0] >= 200 and left[1] <= 60 and left[2] <= 60 and
            right[2] >= 200 and right[0] <= 60 and right[1] <= 60):
        return "A"
    if (left[1] >= 200 and left[0] <= 60 and left[2] <= 60 and
            right[0] >= 200 and right[1] >= 200 and right[2] <= 60):
        return "B"
    return "."


def stripes(width, pixels, lines):
    """Returns (count, None) for the picture, or (None, (row, why))."""
    height = len(pixels) // (width * 3)
    classes = [row_class(width, pixels, y) for y in range(height)]
    found = [y for y, cls in enumerate(classes) if cls != "."]
    if not found:
        return None, (0, "no A or B rows")
    first, last = found[0], found[-1]
    for y in range(first, last + 1):
        if classes[y] == ".":
            return None, (y, "row is not A or B")
    runs = []
    for y in range(first, last + 1):
        cls = classes[y]
        if runs and runs[-1][0] == cls:
            runs[-1][2] = y
        else:
            runs.append([cls, y, y])
    lengths = [end - start + 1 for _, start, end in runs]
    if len(runs) > 2:
        per_line = Counter(lengths[1:-1]).most_common(1)[0][0]
        for (cls, start, _end), length in zip(runs[1:-1], lengths[1:-1]):
            if length != per_line:
                return None, (start, f"{cls} run is {length} rows, not {per_line}")
    if not lines - 4 <= len(runs) <= lines + 4:
        return None, (runs[-1][1],
                      f"{len(runs)} alternating lines, not {lines} +/- 4")
    return len(runs), None


def main():
    if len(sys.argv) != 3:
        print("usage: ppm_stripes.py FILE LINES", file=sys.stderr)
        return 2
    path = sys.argv[1]
    try:
        lines = int(sys.argv[2])
        width, pixels = pixels_of(path)
    except (OSError, ValueError) as error:
        print(f"ppm_stripes: {error}", file=sys.stderr)
        return 2
    count, problem = stripes(width, pixels, lines)
    if problem is not None:
        row, why = problem
        print(f"ppm_stripes: {path}: row {row}: {why}", file=sys.stderr)
        return 1
    print(f"ppm_stripes: {path} has {count} alternating lines")
    return 0


if __name__ == "__main__":
    sys.exit(main())
