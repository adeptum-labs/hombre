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
"""Checks that new code cannot silently bypass a patchable library function.

A library is a class with an init method. Each of its public methods says in
a comment whether it is a gate, "// gate: Name", or no library function,
"// helper:". A gate asks whether its function is patched. A function body,
marked "// body of: Name ..." above its definition, is called only by the
gates and natives of those functions. Everything else that goes around a
vector is counted in tests/gate_allowlist.txt.
"""

import argparse
import re
import sys
from pathlib import Path

# What goes around a vector, or writes one.
SYMBOLS = ("raw_alloc", "raw_free", "free_bytes", "total_bytes", "call_guest",
           "call_native", "kJmpAbsL", "put_native_vector", "put_jump_vector",
           "fill_with_native")
DIRECTORIES = ("common", "kernel")
ALLOW_LIST = "tests/gate_allowlist.txt"

# A function's definition starts at the margin, or one level in for the
# static natives of a struct; its body may follow on the same line.
DEFINITION = re.compile(
    r"^(?: {4}static )?(?! )[\w:<>,*&\[\] ]*?(?:\b\w+::)?\b(\w+)\([^;{]*(?:\{.*|,|)$")
NOT_FUNCTIONS = {"if", "for", "while", "switch", "return", "catch"}


def without_comments(text):
    """The text with comments blanked, its lines kept."""
    blank = lambda match: re.sub(r"[^\n]", " ", match.group(0))
    return re.sub(r'//[^\n]*|/\*.*?\*/', blank, text, flags=re.S)


def snake(name):
    return re.sub(r"(?<=[a-z0-9])(?=[A-Z])|(?<=[A-Z])(?=[A-Z][a-z])", "_", name).lower()


def sources(root):
    for directory in DIRECTORIES:
        for path in sorted((root / directory).rglob("*")):
            if path.suffix in (".cpp", ".hpp"):
                yield path


def enclosing(lines, at):
    """The name of the function whose definition last starts at or above at."""
    for i in range(at, -1, -1):
        match = DEFINITION.match(lines[i])
        if match and match.group(1) not in NOT_FUNCTIONS:
            return match.group(1)
    return None


def library_methods(text):
    """(line number, statement, tag, class) of each public method of the
    libraries."""
    plain = without_comments(text).split("\n")
    raw = text.split("\n")
    found = []
    depth = 0
    classes = []  # open classes: [depth inside, public, methods, is library]
    statement = []
    start = 0
    for number, line in enumerate(plain):
        opened = re.match(r"\s*(class|struct)\s+(\w+)[^;]*\{", line)
        access = re.match(r"\s*(public|private|protected)\s*:", line)
        if opened:
            depth += line.count("{") - line.count("}")
            classes.append([depth, opened.group(1) == "struct", [], False, opened.group(2)])
            statement = []
            continue
        at_member = bool(classes) and depth == classes[-1][0]
        if at_member and access:
            classes[-1][1] = access.group(1) == "public"
            statement = []
        elif at_member and line.strip():
            if not statement:
                start = number
            statement.append(line.strip())
            joined = " ".join(statement)
            if joined.endswith((";", "{", "}")):
                head = joined.split("=")[0]
                if "(" in head and not re.match(
                        r"(using|friend|enum|struct|class|static_assert|static constexpr)\b",
                        joined):
                    name = re.search(r"(\w+)\s*\(", head)
                    if name and name.group(1) == "init":
                        classes[-1][3] = True
                    if classes[-1][1]:
                        above = raw[start - 1] if start > 0 else ""
                        if not above.strip().startswith("//"):
                            above = ""
                        tag = re.search(r"//\s*(gate: \w+|helper:)",
                                        "\n".join([above] + raw[start:number + 1]))
                        classes[-1][2].append(
                            (start + 1, name.group(1) if name else "?",
                             tag.group(1) if tag else None, classes[-1][4]))
                statement = []
        depth += line.count("{") - line.count("}")
        while classes and depth < classes[-1][0]:
            closed = classes.pop()
            if closed[3]:
                found.extend(closed[2])
            statement = []
    return found


def check_bodies(root, texts, findings):
    bodies = {}
    for path, text in texts.items():
        lines = text.split("\n")
        for i, line in enumerate(lines):
            match = re.search(r"//\s*body of:\s*(.+)", line)
            if not match:
                continue
            for next_line in lines[i + 1:]:
                definition = DEFINITION.match(next_line)
                if definition:
                    allowed = {snake(name) for name in match.group(1).split()}
                    bodies[definition.group(1)] = allowed
                    break
    for path, text in texts.items():
        if path.suffix != ".cpp":
            continue
        lines = without_comments(text).split("\n")
        for body, allowed in bodies.items():
            for i, line in enumerate(lines):
                if not re.search(r"\b%s\s*\(" % body, line):
                    continue
                definition = DEFINITION.match(line)
                if definition and definition.group(1) == body:
                    continue
                caller = enclosing(lines, i)
                if caller not in allowed:
                    findings.append("%s:%d: %s called from %s, which is not one of its "
                                    "gates or natives" % (path.relative_to(root), i + 1,
                                                          body, caller))


def check_gate(root, header, line, cls, method, function, texts, findings):
    # A library split into files has its gates in <name>.cpp or a
    # <name>_<part>.cpp beside it.
    source = "\n".join(text for path, text in sorted(texts.items())
                       if path.parent == header.parent and path.suffix == ".cpp"
                       and (path.stem == header.stem
                            or path.stem.startswith(header.stem + "_")))
    plain = without_comments(source)
    match = re.search(r"^[^\n]*\b%s::%s\([^;{]*\{(.*?)^\}" % (cls, method), plain,
                      re.M | re.S)
    if not match or "patched(" not in match.group(1):
        findings.append("%s:%d: gate %s does not call patched in %s"
                        % (header.relative_to(root), line, function, method))


def allowances(root):
    allowed = {}
    path = root / ALLOW_LIST
    if path.exists():
        for line in path.read_text(encoding="utf-8").split("\n"):
            if line.strip() and not line.startswith("#"):
                symbol, file, count, reason = line.split("\t")
                assert reason.strip(), "an allowance needs a reason: " + line
                allowed[(symbol, file)] = int(count)
    return allowed


def counted(root, texts, findings):
    """What the tree holds of everything the allow-list counts."""
    counts = {}
    for path, text in texts.items():
        name = path.relative_to(root).as_posix()
        plain = without_comments(text)
        for symbol in SYMBOLS:
            n = len(re.findall(r"\b%s\b" % symbol, plain))
            if n:
                counts[(symbol, name)] = n
        # A library's header is in libs/ or in its own directory below it.
        if path.suffix != ".hpp" or "libs" not in (path.parent.name,
                                                    path.parent.parent.name):
            continue
        for line, method, tag, cls in library_methods(text):
            if tag is None:
                counts[("ungated", name)] = counts.get(("ungated", name), 0) + 1
            elif tag.startswith("gate: "):
                check_gate(root, path, line, cls, method, tag[6:], texts, findings)
    return counts


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parent.parent)
    parser.add_argument("--list", action="store_true",
                        help="print the counts as allow-list lines")
    args = parser.parse_args()
    root = args.root.resolve()
    texts = {path: path.read_text(encoding="utf-8") for path in sources(root)}
    findings = []
    check_bodies(root, texts, findings)
    counts = counted(root, texts, findings)
    if args.list:
        for (symbol, name), count in sorted(counts.items()):
            print("%s\t%s\t%d\treason" % (symbol, name, count))
        return 0
    allowed = allowances(root)
    for key in sorted(set(counts) | set(allowed)):
        have = counts.get(key, 0)
        may = allowed.get(key, 0)
        if have != may:
            what = "ungated methods" if key[0] == "ungated" else key[0]
            findings.append("%s:1: %s: %d, the list allows %d" % (key[1], what, have, may))
    for finding in findings:
        print(finding)
    return 1 if findings else 0


if __name__ == "__main__":
    sys.exit(main())
