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
"""Fails when a binary PPM picture has fewer distinct colours than wanted.

usage: ppm_flat.py FILE MINIMUM

A screen with one colour or a few is a demo that never started or a window
that never drew. Exits 0 when FILE holds at least MINIMUM colours.
"""

import sys

import ppm_colours


def main():
    if len(sys.argv) != 3:
        print("usage: ppm_flat.py FILE MINIMUM", file=sys.stderr)
        return 2
    try:
        _, pixels = ppm_colours.pixels_of(sys.argv[1])
    except (OSError, ValueError) as error:
        print(f"ppm_flat: {error}", file=sys.stderr)
        return 2
    colours = {pixels[at:at + 3] for at in range(0, len(pixels) - 2, 3)}
    if len(colours) < int(sys.argv[2]):
        print(f"ppm_flat: {sys.argv[1]} has {len(colours)} colours, "
              f"wanted {sys.argv[2]}", file=sys.stderr)
        return 1
    print(f"ppm_flat: {sys.argv[1]} has {len(colours)} colours")
    return 0


if __name__ == "__main__":
    sys.exit(main())
