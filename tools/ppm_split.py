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
"""Reports whether a binary PPM shows its colour splits a line late.

usage: ppm_split.py FILE MARK BEFORE AFTER

Looks down the middle column of a P6 PPM with maxval 255 for runs of rows
in colour MARK, each a line of the picture shown above a split, and exits
0 when there is one, rows in AFTER show somewhere, and every MARK run has
rows in BEFORE under it, at least as many as itself less one: the line
below the marker keeps its colour from before the split. A split that
comes later than that only shows more BEFORE rows. Otherwise prints what
it found and exits 1. Colours are RRGGBB.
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


def runs_down(width, pixels, x):
    """Returns the column x of the raster as (colour, rows) runs, top down."""
    runs = []
    height = len(pixels) // (width * 3)
    for y in range(height):
        at = (y * width + x) * 3
        colour = pixels[at:at + 3]
        if runs and runs[-1][0] == colour:
            runs[-1][1] += 1
        else:
            runs.append([colour, 1])
    return runs


def split_found(runs, mark, before, after):
    """Returns an empty string when the runs show the splits, else why not."""
    marks = 0
    for at, (colour, rows) in enumerate(runs):
        if colour != mark:
            continue
        marks += 1
        under = runs[at + 1:at + 2]
        if not under or under[0][0] != before or under[0][1] < rows - 1:
            seen = " ".join(f"{c.hex().upper()}x{n}" for c, n in runs[at:at + 3])
            return f"split {marks}, a line early: {seen}"
    if marks == 0:
        return "no marker rows"
    if all(colour != after for colour, _ in runs):
        return "no split"
    return ""


def main():
    if len(sys.argv) != 5:
        print("usage: ppm_split.py FILE MARK BEFORE AFTER", file=sys.stderr)
        return 2
    try:
        width, pixels = pixels_of(sys.argv[1])
        mark, before, after = (bytes.fromhex(text) for text in sys.argv[2:])
    except (OSError, ValueError) as error:
        print(f"ppm_split: {error}", file=sys.stderr)
        return 2
    why = split_found(runs_down(width, pixels, width // 2), mark, before, after)
    if why:
        print(f"ppm_split: {sys.argv[1]}: {why}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
