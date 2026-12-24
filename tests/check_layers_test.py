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
"""Tests tools/check_layers.py on small source trees."""

import os
import subprocess
import sys
import tempfile
import unittest

SCRIPT = os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir, "tools",
                      "check_layers.py")


def check(files):
    """The exit code and output of the script on a tree of {path: text}."""
    with tempfile.TemporaryDirectory() as root:
        for path, text in files.items():
            full = os.path.join(root, path)
            os.makedirs(os.path.dirname(full), exist_ok=True)
            with open(full, "w", encoding="utf-8") as out:
                out.write(text)
        done = subprocess.run([sys.executable, "-I", SCRIPT, "--root", root],
                              capture_output=True, text=True, check=False)
        return done.returncode, done.stdout + done.stderr


class CheckLayers(unittest.TestCase):
    def test_folders_in_layers_pass(self):
        code, out = check({
            "common/types.hpp": "",
            "common/libs/exec/exec.hpp": '#include "../../types.hpp"\n',
            "common/libs/dos/dos.cpp": '#include "../exec/exec.hpp"\n#include "dos.hpp"\n',
            "common/libs/dos/dos.hpp": "",
            "kernel/run.cpp": '#include "../common/libs/dos/dos.hpp"\n'})
        self.assertEqual((code, out), (0, ""))

    def test_two_folders_that_include_each_other_fail(self):
        code, out = check({
            "common/libs/exec/exec.hpp": '\n#include "../dos/dos.hpp"\n',
            "common/libs/dos/dos.hpp": '#include "../exec/exec.hpp"\n'})
        self.assertEqual(code, 1)
        self.assertIn("common/libs/dos, common/libs/exec", out)
        self.assertIn("common/libs/exec/exec.hpp:2: includes common/libs/dos/dos.hpp", out)

    def test_a_ring_through_sources_and_a_third_folder_fails(self):
        code, out = check({
            "common/types.hpp": "",
            "common/mem.cpp": '#include "shell/shell.hpp"\n',
            "common/shell/shell.hpp": "",
            "common/shell/shell.cpp": '  #  include "../monitor/ui.hpp"\n',
            "common/monitor/ui.hpp": '#include "../types.hpp"\n',
            "kernel/run.cpp": '#include "../common/types.hpp"\n'})
        self.assertEqual(code, 1)
        self.assertIn("each other: common, common/monitor, common/shell\n", out)
        self.assertNotIn("kernel", out)

    def test_what_is_included_from_elsewhere_does_not_count(self):
        code, out = check({
            "common/a/a.hpp": '#include "generated.hpp"\n#include "../../build/b.hpp"\n',
            "build/b.hpp": '#include "../common/b/b.hpp"\n',
            "common/b/b.hpp": '#include "../a/a.hpp"\n#include <vector>\n'})
        self.assertEqual((code, out), (0, ""))

    def test_a_commented_out_include_does_not_count(self):
        code, out = check({
            "common/a/a.hpp": '/*\n#include "../b/b.hpp"\n*/\n//#include "../b/b.hpp"\n',
            "common/b/b.hpp": '// a/*.hpp\n#include "../a/a.hpp"\n'})
        self.assertEqual((code, out), (0, ""))

    def test_the_rarest_includes_come_first_and_the_many_are_cut(self):
        files = {"common/libs/dos/%d.hpp" % i: '// "*/\n#include "../exec/exec.hpp"\n'
                 for i in range(5)}
        files["common/libs/exec/exec.hpp"] = '#include "../dos/0.hpp"\n'
        code, out = check(files)
        self.assertEqual(code, 1)
        lines = out.split("\n")
        self.assertEqual(lines[1], "  common/libs/exec includes common/libs/dos, 1 in all:")
        self.assertEqual(lines[3], "  common/libs/dos includes common/libs/exec, 5 in all:")
        self.assertEqual(len(lines), 8)

    def test_folders_below_a_folder_belong_to_it(self):
        code, _ = check({
            "kernel/run.hpp": '#include "amiga/run.hpp"\n',
            "kernel/amiga/run.hpp": "",
            "kernel/amiga/run.cpp": '#include "../run.hpp"\n'})
        self.assertEqual(code, 0)


if __name__ == "__main__":
    unittest.main()
