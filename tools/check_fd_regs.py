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
"""Checks the register lists of the FunctionDef tables against the FD files.

The FD files of the Amiga developer kit, under docs/NDK, are only read. The
check is skipped where they are absent.
"""

import argparse
import re
import sys
from pathlib import Path

DEFINITION = re.compile(
    r"FunctionDef\s+\w+\s*\{\s*(\w+)_lvo::\w+\s*,\s*\"(\w+)\"\s*,[^,]+,\s*(\d+)\s*,\s*"
    r"\{([^}]*)\}")
FUNCTION = re.compile(r"^(\w+)\([^)]*\)\(([^)]*)\)")
# The libraries whose FD file is not named after them.
FD_NAMES = {"workbench": "wb"}
# Functions the FD files list only as private, with no registers to compare.
PRIVATE = {("workbench", "StartWorkbench"), ("workbench", "WBConfig")}


def fd_registers(path):
    found = {}
    for line in path.read_text(encoding="latin-1").split("\n"):
        match = FUNCTION.match(line.strip())
        if match:
            found[match.group(1)] = [reg.lower() for reg in
                                     re.split(r"[,/]", match.group(2)) if reg]
    return found


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    root_default = Path(__file__).resolve().parent.parent
    parser.add_argument("--root", type=Path, default=root_default)
    parser.add_argument("--ndk", type=Path, help="the directory with the FD directory")
    args = parser.parse_args()
    root = args.root.resolve()
    fd_dir = (args.ndk or root / "docs" / "NDK") / "FD"
    if not fd_dir.is_dir():
        print("check_fd_regs: skipped, no docs/NDK")
        return 0
    libraries = {}
    findings = []
    for path in sorted((root / "common").rglob("*.cpp")):
        text = path.read_text(encoding="utf-8")
        for match in DEFINITION.finditer(text):
            library, name, count, listed = match.groups()
            line = text.count("\n", 0, match.start()) + 1
            where = "%s:%d" % (path.relative_to(root), line)
            if (library, name) in PRIVATE:
                continue
            fd = "%s_lib.fd" % FD_NAMES.get(library, library)
            if library not in libraries:
                file = fd_dir / fd
                libraries[library] = fd_registers(file) if file.exists() else None
            known = libraries[library]
            if known is None or name not in known:
                findings.append("%s: %s: not in %s" % (where, name, fd))
                continue
            here = re.findall(r"Reg::(\w+)", listed)
            here = [reg.lower() for reg in here]
            if here != known[name] or int(count) != len(here):
                findings.append("%s: %s: %s here, %s in %s"
                                % (where, name, ",".join(here), ",".join(known[name]), fd))
    for finding in findings:
        print(finding)
    return 1 if findings else 0


if __name__ == "__main__":
    sys.exit(main())
