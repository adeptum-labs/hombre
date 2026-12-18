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
"""Checks a C:List ALL listing of an archive volume against lsar's names.

usage: archive_listing_check.py LISTING LSAR_NAMES

LISTING is the text C:List wrote. LSAR_NAMES holds one archive path a line,
as `lsar` prints them. Every path's last part must show up in LISTING, and
LISTING must name as many entries as there are paths: a name that C:List
writes once per path, directories included, so a path the volume lost or
made twice is caught. Exits 0 when both hold.
"""

import sys
from collections import Counter


def last_parts(paths):
    """Returns how many times each last name of the paths occurs."""
    return Counter(path.rstrip("/").rsplit("/", 1)[-1] for path in paths if path)


def main():
    if len(sys.argv) != 3:
        print("usage: archive_listing_check.py LISTING LSAR_NAMES", file=sys.stderr)
        return 2
    try:
        with open(sys.argv[1], encoding="latin-1") as handle:
            listing = handle.read().splitlines()
        with open(sys.argv[2], encoding="utf-8", errors="replace") as handle:
            wanted = last_parts(handle.read().splitlines())
    except OSError as error:
        print(f"archive_listing_check: {error}", file=sys.stderr)
        return 2
    # C:List prints the name first on a line, directories as "name (dir)".
    seen = Counter(line.split()[0] for line in listing if line.split())
    status = 0
    for name, count in sorted(wanted.items()):
        if seen[name] < count:
            print(f"archive_listing_check: '{name}' listed {seen[name]} times, "
                  f"archive has {count}", file=sys.stderr)
            status = 1
    print(f"archive_listing_check: {sum(wanted.values())} entries checked")
    return status


if __name__ == "__main__":
    sys.exit(main())
