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
"""Fails when a binary PPM picture still shows the screen of earlier ones.

usage: ppm_moved.py FILE STILL [STILL ...]

The rows that show something and are the same in every STILL picture are
the standing parts of that screen, whatever scrolls or blinks on it. Exits 0
when most of them differ in FILE, and 1 when the screen is still up or the
STILL pictures have no standing row.
"""

import sys

import ppm_colours


def rows_of(path):
    width, pixels = ppm_colours.pixels_of(path)
    size = width * 3
    return [pixels[at:at + size] for at in range(0, len(pixels), size)]


def main():
    if len(sys.argv) < 3:
        print("usage: ppm_moved.py FILE STILL [STILL ...]", file=sys.stderr)
        return 2
    try:
        rows = rows_of(sys.argv[1])
        stills = [rows_of(path) for path in sys.argv[2:]]
    except (OSError, ValueError) as error:
        print(f"ppm_moved: {error}", file=sys.stderr)
        return 2
    standing = [at for at, row in enumerate(stills[0])
                if row != row[:3] * (len(row) // 3)
                and all(still[at:at + 1] == [row] for still in stills[1:])]
    if not standing:
        print("ppm_moved: the still pictures have no standing row", file=sys.stderr)
        return 1
    kept = sum(rows[at:at + 1] == [stills[0][at]] for at in standing)
    message = f"ppm_moved: {sys.argv[1]} keeps {kept} of {len(standing)} standing rows"
    if 2 * kept >= len(standing):
        print(message, file=sys.stderr)
        return 1
    print(message)
    return 0


if __name__ == "__main__":
    sys.exit(main())
