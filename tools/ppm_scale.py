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

sys.path.insert(0, str(Path(__file__).resolve().parent))
from ppm_colours import read_header


def first_row(y, shown, host):
    """The first host row of screen row y: ceil(y * host / shown)."""
    return -(-y * host // shown)


def without(line, span):
    """The line without the positions in span, a (first, end) pair or None."""
    return line if span is None else line[:span[0]] + line[span[1]:]


def breaks(lines, shown, host, cross_span, along_span):
    """Returns the host lines that differ from the first line of their screen line.

    along_span is the range of host lines whose crossing positions in
    cross_span are left out of the comparison, the place of the pointer.
    """
    bad = []
    for y in range(shown):
        first = first_row(y, shown, host)
        for h in range(first + 1, first_row(y + 1, shown, host)):
            ignored = along_span is not None and along_span[0] <= h < along_span[1]
            ref_ignored = along_span is not None and along_span[0] <= first < along_span[1]
            span = cross_span if ignored or ref_ignored else None
            if without(lines[h], span) != without(lines[first], span):
                bad.append(h)
    return bad


def main():
    args = sys.argv[1:]
    ignore = None
    if len(args) == 8 and args[3] == "--ignore":
        ignore = [int(value) for value in args[4:]]
        args = args[:3]
    if len(args) != 3:
        print("usage: ppm_scale.py FILE WIDTH HEIGHT [--ignore X Y W H]", file=sys.stderr)
        return 2
    path, width, height = args[0], int(args[1]), int(args[2])
    data = Path(path).read_bytes()
    host_w, host_h, offset = read_header(data)
    raster = data[offset:offset + host_w * host_h * 3]
    if len(raster) != host_w * host_h * 3:
        print(f"{path}: truncated picture", file=sys.stderr)
        return 1
    rows = [raster[y * host_w * 3:(y + 1) * host_w * 3] for y in range(host_h)]
    columns = [tuple(raster[(y * host_w + x) * 3:(y * host_w + x) * 3 + 3] for y in range(host_h))
               for x in range(host_w)]
    row_span = column_span = None
    if ignore is not None:
        x, y, w, h = ignore
        column_span, row_span = (x, x + w), (y, y + h)
    bad_rows = breaks(rows, height, host_h, None if column_span is None else
                      (column_span[0] * 3, column_span[1] * 3), row_span)
    bad_columns = breaks(columns, width, host_w, row_span, column_span)
    if bad_rows or bad_columns:
        print(f"{path}: not a {width}x{height} screen scaled to {host_w}x{host_h}: "
              f"host rows {bad_rows[:8]} columns {bad_columns[:8]} differ from their screen line",
              file=sys.stderr)
        return 1
    colours = {rows[first_row(y, height, host_h)][first_row(x, width, host_w) * 3:][:3]
               for y in range(height) for x in range(width)}
    if len(colours) < 3:
        print(f"{path}: the screen has {len(colours)} colours, expected a drawn picture", file=sys.stderr)
        return 1
    print(f"{path}: {width}x{height} screen scaled to {host_w}x{host_h}, {len(colours)} colours")
    return 0


if __name__ == "__main__":
    sys.exit(main())
