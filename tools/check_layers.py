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
"""Checks that no folders of the sources include each other in a ring.

A folder is one directly below common/ or below common/libs/, the files
directly in either, kernel/, loader/ or bios/, each with all below it. The sources
in a folder count as well as its headers: what a source includes, its folder
cannot be built without.
"""

import argparse
import os
import re
import sys
from pathlib import Path

DIRECTORIES = ("common", "kernel", "loader", "bios")
SUFFIXES = (".cpp", ".hpp", ".c", ".h")
INCLUDE = re.compile(r'\s*#\s*include\s+"([^"]+)"')
# How many includes from one folder to another a message shows.
SHOWN = 3


def without_block_comments(text):
    """The text with /* */ comments blanked, its lines kept. A line comment
    or a string that holds a comment's start does not open one."""
    keep = lambda match: (re.sub(r"[^\n]", " ", match.group(0))
                          if match.group(0).startswith("/*") else match.group(0))
    return re.sub(r'"(?:\\.|[^"\\\n])*"|//[^\n]*|/\*.*?\*/', keep, text, flags=re.S)


def folder(name):
    """The folder the file of that name, relative to the root, belongs to."""
    parts = name.split("/")[:-1]
    if parts[0] != "common":
        return parts[0]
    return "/".join(parts[:3 if parts[1:2] == ["libs"] else 2])


def includes(root):
    """{(folder, included folder): ["file:line: includes file", ...]}. An
    include not found beside its file is a generated or third-party one."""
    found = {}
    for directory in DIRECTORIES:
        for path in sorted((root / directory).rglob("*")):
            if path.suffix not in SUFFIXES:
                continue
            name = path.relative_to(root).as_posix()
            text = without_block_comments(path.read_text(encoding="utf-8"))
            for number, line in enumerate(text.split("\n"), 1):
                match = INCLUDE.match(line)
                if not match:
                    continue
                target = os.path.normpath(os.path.join(os.path.dirname(name), match.group(1)))
                if target.split("/")[0] not in DIRECTORIES or not (root / target).is_file():
                    continue
                edge = (folder(name), folder(target))
                if edge[0] != edge[1]:
                    found.setdefault(edge, []).append(
                        "%s:%d: includes %s" % (name, number, target))
    return found


def reached(edges, start):
    """The folders start includes, directly or through others."""
    seen = set()
    left = [start]
    while left:
        at = left.pop()
        for source, target in edges:
            if source == at and target not in seen:
                seen.add(target)
                left.append(target)
    return seen


def rings(edges):
    """The sets of folders that all reach each other."""
    reach = {name: reached(edges, name) for edge in edges for name in edge}
    found = []
    for name in sorted(reach):
        if name in reach[name] and not any(name in ring for ring in found):
            found.append(sorted(other for other in reach[name] if name in reach[other]))
    return found


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parent.parent)
    edges = includes(parser.parse_args().root.resolve())
    found = rings(edges)
    for ring in found:
        print("folders that include each other: " + ", ".join(ring))
        inside = [edge for edge in edges if edge[0] in ring and edge[1] in ring]
        # The includes to remove are most likely where there are fewest.
        for edge in sorted(inside, key=lambda edge: (len(edges[edge]), edge)):
            lines = edges[edge]
            print("  %s includes %s, %d in all:" % (edge + (len(lines),)))
            for line in lines[:SHOWN]:
                print("    " + line)
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())
