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
"""Tests of tools/check_gates.py, tools/check_fd_regs.py,
tools/ppm_isolated.py, tools/ppm_moved.py, tools/pace_check.sh,
tools/host_waits.py, tools/check_wait_halts.sh and tools/check_disk.sh."""
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

TOOLS = os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir, "tools")

HEADER = """class Thing {
public:
    bool init(int x);  // helper: setup
    u32 make(u32 n);   // gate: Make
private:
    u32 make_body(u32 n);
};
"""

SOURCE = """u32 Thing::make(u32 n) {
    if (exec_->patched(slots_[0])) {
        return 0;
    }
    return make_body(n);
}

// body of: Make
u32 Thing::make_body(u32 n) {
    return n;
}

constexpr FunctionDef kMake{thing_lvo::Make, "Make", ThingOps::make, 2,
                            {Reg::D0, Reg::A1}, false, 0, false};
"""

FD = """* thing
##base _ThingBase
##bias 30
Make(size,at)(d0,a1)
##end
"""


class Tree:
    """A source tree with one library, and its FD file."""

    def __init__(self, header=HEADER, source=SOURCE, allow="", fd=FD, sources=None,
                 header_path="common/libs/thing.hpp"):
        self.dir = tempfile.mkdtemp()
        self.write(header_path, header)
        if sources is None:
            sources = {"common/libs/thing.cpp": source}
        for path, text in sources.items():
            self.write(path, text)
        self.write("tests/gate_allowlist.txt", allow)
        if fd is not None:
            self.write("docs/NDK/FD/thing_lib.fd", fd)

    def write(self, path, text):
        full = os.path.join(self.dir, path)
        os.makedirs(os.path.dirname(full), exist_ok=True)
        with open(full, "w", encoding="utf-8") as out:
            out.write(text)

    def run(self, tool):
        args = [sys.executable, "-I", os.path.join(TOOLS, tool), "--root", self.dir]
        result = subprocess.run(args, capture_output=True, text=True)
        shutil.rmtree(self.dir)
        return result


class Gates(unittest.TestCase):
    def check(self, tree, expected):
        result = tree.run("check_gates.py")
        if expected is None:
            self.assertEqual(result.returncode, 0, result.stdout)
        else:
            self.assertEqual(result.returncode, 1, result.stdout)
            self.assertIn(expected, result.stdout)

    def test_a_clean_tree_passes(self):
        self.check(Tree(), None)

    def test_a_body_called_from_elsewhere(self):
        source = SOURCE + "\nvoid Thing::other() {\n    make_body(1);\n}\n"
        self.check(Tree(source=source), "make_body called from other")

    def test_a_body_called_from_a_native_defined_outside_its_struct(self):
        source = SOURCE + ("\nvoid ThingOps::make(void* ctx, Machine& m) {\n"
                           "    native::set_result(m,\n"
                           "                       of(ctx).make_body(m.cpu.d[0]));\n}\n")
        self.check(Tree(source=source), None)

    def test_an_untagged_public_method(self):
        header = HEADER.replace("    u32 make(u32 n);   // gate: Make\n",
                                "    u32 make(u32 n);   // gate: Make\n    void loose();\n")
        self.check(Tree(header=header), "ungated methods: 1, the list allows 0")
        allow = "ungated\tcommon/libs/thing.hpp\t1\tnot gated yet\n"
        self.check(Tree(header=header, allow=allow), None)

    def test_an_allowance_that_is_too_large(self):
        allow = "ungated\tcommon/libs/thing.hpp\t1\tnot gated yet\n"
        self.check(Tree(allow=allow), "ungated methods: 0, the list allows 1")

    def test_a_gate_that_does_not_ask(self):
        source = SOURCE.replace("exec_->patched(slots_[0])", "n == 0")
        self.check(Tree(source=source), "gate Make does not call patched")

    def test_a_bypass_not_on_the_list(self):
        source = SOURCE + "\nvoid Thing::run() {\n    jit->call_guest(1, 2);\n}\n"
        self.check(Tree(source=source), "call_guest: 1, the list allows 0")
        allow = "call_guest\tcommon/libs/thing.cpp\t1\ta hook\n"
        self.check(Tree(source=source, allow=allow), None)

    def test_a_comment_is_no_bypass(self):
        source = SOURCE + "\n// call_guest is not made here.\n"
        self.check(Tree(source=source), None)

    def test_a_library_split_in_its_directory(self):
        gate, body = SOURCE.split("\n// body of: Make\n")
        sources = {"common/libs/thing/thing.cpp": "// body of: Make\n" + body,
                   "common/libs/thing/thing_make.cpp": gate}
        self.check(Tree(sources=sources, header_path="common/libs/thing/thing.hpp"), None)

    def test_a_gate_in_a_source_not_named_after_the_library(self):
        gate, body = SOURCE.split("\n// body of: Make\n")
        sources = {"common/libs/thing/thing.cpp": "// body of: Make\n" + body,
                   "common/libs/thing/other_make.cpp": gate}
        self.check(Tree(sources=sources, header_path="common/libs/thing/thing.hpp"),
                   "gate Make does not call patched")


class Registers(unittest.TestCase):
    def test_matching_registers_pass(self):
        result = Tree().run("check_fd_regs.py")
        self.assertEqual(result.returncode, 0, result.stdout)

    def test_a_wrong_register_fails(self):
        result = Tree(source=SOURCE.replace("Reg::A1", "Reg::A0")).run("check_fd_regs.py")
        self.assertEqual(result.returncode, 1, result.stdout)
        self.assertIn("Make: d0,a0 here, d0,a1 in thing_lib.fd", result.stdout)

    def test_the_workbench_file_and_its_private_functions(self):
        source = SOURCE + (
            '\nconstexpr FunctionDef kStart{workbench_lvo::StartWorkbench, "StartWorkbench",\n'
            '    Ops::start, 1, {Reg::D0}, false, 0, false};\n'
            'constexpr FunctionDef kDrop{workbench_lvo::RemoveAppIcon, "RemoveAppIcon",\n'
            '    Ops::drop, 1, {Reg::A1}, false, 0, false};\n')
        tree = Tree(source=source)
        tree.write("docs/NDK/FD/wb_lib.fd", "##private\nwbPrivate0()()\n##public\n"
                                            "RemoveAppIcon(appIcon)(a0)\n")
        result = tree.run("check_fd_regs.py")
        self.assertIn("RemoveAppIcon: a1 here, a0 in wb_lib.fd", result.stdout)
        self.assertNotIn("StartWorkbench", result.stdout)

    def test_without_the_ndk_it_is_skipped(self):
        result = Tree(fd=None).run("check_fd_regs.py")
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn("check_fd_regs: skipped, no docs/NDK", result.stdout)


HOMBRE_FD = """* thing, Hombre's own
##base _ThingBase
##bias 3000
##public
MakeMore(size)(d0)
Drop(thing)(a0)
##end
"""

LVO_HEADER = """namespace thing_lvo {
constexpr u32 Make = 30;
constexpr u32 MakeMore = 3000;
constexpr u32 Drop = 3006;
}
"""


class HombreOffsets(unittest.TestCase):
    def tree(self, fd=HOMBRE_FD, lvo=LVO_HEADER, ndk=FD):
        tree = Tree(fd=ndk)
        tree.write("sdk/fd/thing_hombre_lib.fd", fd)
        tree.write("common/libs/thing/thing_lvo.hpp", lvo)
        return tree

    def test_matching_offsets_pass(self):
        result = self.tree().run("check_fd_regs.py")
        self.assertEqual(result.returncode, 0, result.stdout)

    def test_a_wrong_offset_fails(self):
        result = self.tree(lvo=LVO_HEADER.replace("3006", "3012")).run("check_fd_regs.py")
        self.assertEqual(result.returncode, 1, result.stdout)
        self.assertIn("Drop: -3006 in thing_hombre_lib.fd, -3012 in thing_lvo.hpp",
                      result.stdout)

    def test_a_missing_constant_fails(self):
        lvo = LVO_HEADER.replace("constexpr u32 Drop = 3006;\n", "")
        result = self.tree(lvo=lvo).run("check_fd_regs.py")
        self.assertEqual(result.returncode, 1, result.stdout)
        self.assertIn("Drop: not in thing_lvo.hpp", result.stdout)

    def test_a_name_the_ndk_has_fails(self):
        fd = HOMBRE_FD.replace("MakeMore", "Make")
        lvo = LVO_HEADER.replace("constexpr u32 Make = 30;\n", "").replace("MakeMore", "Make")
        result = self.tree(fd=fd, lvo=lvo).run("check_fd_regs.py")
        self.assertEqual(result.returncode, 1, result.stdout)
        self.assertIn("Make: in both thing_lib.fd and thing_hombre_lib.fd", result.stdout)

    def test_offsets_inside_the_ndk_fail(self):
        fd = HOMBRE_FD.replace("##bias 3000", "##bias 30")
        lvo = LVO_HEADER.replace("3000", "30").replace("3006", "36")
        result = self.tree(fd=fd, lvo=lvo).run("check_fd_regs.py")
        self.assertEqual(result.returncode, 1, result.stdout)
        self.assertIn("thing_hombre_lib.fd starts at -30, inside the -30 thing_lib.fd reserves",
                      result.stdout)

    def test_it_runs_without_the_ndk(self):
        result = self.tree(lvo=LVO_HEADER.replace("3006", "3012"), ndk=None).run(
            "check_fd_regs.py")
        self.assertEqual(result.returncode, 1, result.stdout)
        self.assertIn("Drop: -3006 in thing_hombre_lib.fd", result.stdout)
        self.assertIn("check_fd_regs: skipped, no docs/NDK", result.stdout)


class Isolated(unittest.TestCase):
    def run_isolated(self, lit, maximum=4):
        directory = tempfile.mkdtemp()
        path = os.path.join(directory, "shot.ppm")
        try:
            pixels = bytearray(8 * 8 * 3)
            for x, y in lit:
                at = (y * 8 + x) * 3
                pixels[at:at + 3] = b"\xff\xff\xff"
            with open(path, "wb") as out:
                out.write(b"P6\n8 8\n255\n" + pixels)
            return subprocess.run(
                [sys.executable, "-I", os.path.join(TOOLS, "ppm_isolated.py"),
                 path, "0", "8", str(maximum)],
                capture_output=True, text=True)
        finally:
            shutil.rmtree(directory)

    def test_a_flat_picture_has_none(self):
        result = self.run_isolated([])
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("has 0 isolated pixels", result.stdout)

    def test_a_lone_lit_pixel_counts(self):
        result = self.run_isolated([(2, 2)])
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("has 1 isolated pixels", result.stdout)
        result = self.run_isolated([(2, 2)], maximum=0)
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("has 1 isolated pixels", result.stderr)

    def test_a_lit_pair_is_not_isolated(self):
        result = self.run_isolated([(2, 2), (4, 2)])
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("has 0 isolated pixels", result.stdout)


class Moved(unittest.TestCase):
    def run_moved(self, picture, stills):
        """The exit code of ppm_moved.py for pictures 4 pixels wide, each a
        list of rows written as one letter per pixel."""
        colours = {".": b"\0\0\0", "a": b"\xff\0\0", "b": b"\0\xff\0"}
        directory = tempfile.mkdtemp()
        try:
            paths = []
            for number, rows in enumerate([picture] + stills):
                paths.append(os.path.join(directory, f"{number}.ppm"))
                with open(paths[-1], "wb") as out:
                    out.write(f"P6\n4 {len(rows)}\n255\n".encode())
                    out.write(b"".join(colours[pixel] for row in rows for pixel in row))
            code = "import sys; sys.path.insert(0, sys.argv.pop(1)); import ppm_moved; " \
                   "sys.exit(ppm_moved.main())"
            return subprocess.run([sys.executable, "-I", "-c", code, TOOLS] + paths,
                                  capture_output=True, text=True)
        finally:
            shutil.rmtree(directory)

    STILLS = [["a.a.", "b..b", "a...", "...."], ["a.a.", "b..b", "...a", "...."]]

    def test_the_same_screen_has_not_moved(self):
        result = self.run_moved(["a.a.", "b..b", "..a.", "...."], self.STILLS)
        self.assertEqual(result.returncode, 1, result.stdout)
        self.assertIn("keeps 2 of 2 standing rows", result.stderr)

    def test_another_screen_has_moved(self):
        result = self.run_moved([".a.a", ".bb.", "a...", "...."], self.STILLS)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("keeps 0 of 2 standing rows", result.stdout)

    def test_stills_with_nothing_standing_prove_nothing(self):
        result = self.run_moved(["a.a."], [["a..."], ["...a"]])
        self.assertEqual(result.returncode, 1, result.stdout)
        self.assertIn("no standing row", result.stderr)


# A boot_check.sh that takes its boots from the file "runs", one a line: the
# exit status and what reaches the serial log.
FAKE_BOOT_CHECK = """#!/usr/bin/env bash
dir=$(dirname "$0")
echo "$*" >> "$dir/boots"
IFS='|' read -r status log <<< "$(sed -n "$(wc -l < "$dir/boots")p" "$dir/runs")"
printf '%b' "$log" > "$HOMBRE_BUILD/serial.log"
exit "$status"
"""

PASSED = "0|pacetest: 40 ticks, 49 steps\\nm68k: C:pacetest returned 0\\n"
OUT_OF_RANGE = "1|pacetest: 40 ticks, 31 steps\\nm68k: C:pacetest returned 20\\n"


class PaceCheck(unittest.TestCase):
    def run_pace(self, *runs):
        """The result of pace_check.sh and how often it booted, for boots
        that go as the runs say."""
        directory = tempfile.mkdtemp()
        try:
            shutil.copy(os.path.join(TOOLS, "pace_check.sh"), directory)
            with open(os.path.join(directory, "boot_check.sh"), "w") as out:
                out.write(FAKE_BOOT_CHECK)
            os.chmod(os.path.join(directory, "boot_check.sh"), 0o755)
            with open(os.path.join(directory, "runs"), "w") as out:
                out.write("".join(run + "\n" for run in runs))
            result = subprocess.run(
                ["bash", os.path.join(directory, "pace_check.sh"),
                 "pacetest a1200, smp 1", "--smp", "1", "a marker"],
                capture_output=True, text=True,
                env=dict(os.environ, HOMBRE_BUILD=directory))
            with open(os.path.join(directory, "boots")) as boots:
                lines = boots.read().splitlines()
            for line in lines:
                self.assertEqual(
                    line, "--absent m68k: C:pacetest returned 20 --smp 1 a marker")
            return result, len(lines)
        finally:
            shutil.rmtree(directory)

    def test_a_step_that_passes_boots_once_and_says_nothing(self):
        result, boots = self.run_pace(PASSED)
        self.assertEqual((result.returncode, boots), (0, 1), result.stderr)
        self.assertEqual(result.stderr, "")

    def test_counts_out_of_range_once_are_reported_and_booted_again(self):
        result, boots = self.run_pace(OUT_OF_RANGE, PASSED)
        self.assertEqual((result.returncode, boots), (0, 2), result.stderr)
        self.assertIn("pacetest a1200, smp 1: 40 ticks, 31 steps out of range, "
                      "boot 1 of 3", result.stderr)

    def test_counts_out_of_range_in_every_boot_fail(self):
        result, boots = self.run_pace(*[OUT_OF_RANGE] * 3, PASSED)
        self.assertEqual((result.returncode, boots), (1, 3), result.stderr)

    def test_another_failure_is_final(self):
        result, boots = self.run_pace("1|panic: here\\n", PASSED)
        self.assertEqual((result.returncode, boots), (1, 1), result.stderr)

    def test_a_panic_beside_counts_out_of_range_is_final(self):
        result, boots = self.run_pace(OUT_OF_RANGE + "panic: here\\n", PASSED)
        self.assertEqual((result.returncode, boots), (1, 1), result.stderr)

    def test_another_failure_after_counts_out_of_range_is_final(self):
        result, boots = self.run_pace(OUT_OF_RANGE, "1|panic: here\\n", PASSED)
        self.assertEqual((result.returncode, boots), (1, 2), result.stderr)


class HostWaits(unittest.TestCase):
    """The log has a line a second, and the host kept processor 1 waiting for
    300 ms before line 3 and 2 ms before every other."""

    def setUp(self):
        self.dir = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.dir)
        self.waits = os.path.join(self.dir, "waits")
        self.log = os.path.join(self.dir, "log")
        waited = 0
        with open(self.waits, "w", encoding="utf-8") as out:
            for tenth in range(100):
                if tenth % 10 == 5:
                    waited += 300000 if tenth == 25 else 2000
                print(5000 + tenth * 100, tenth // 10, 0, waited, file=out)

    def run_tool(self, *args):
        return subprocess.run([sys.executable, "-I", os.path.join(TOOLS, "host_waits.py"), *args],
                              capture_output=True, text=True)

    def waited(self, line, cpu, span_ms):
        result = self.run_tool("waited", self.waits, str(line), str(cpu), str(span_ms))
        self.assertEqual(result.returncode, 0, result.stderr)
        return int(result.stdout)

    def test_the_wait_is_of_the_time_before_the_line(self):
        self.assertEqual(self.waited(3, 1, 1000), 300000)
        self.assertEqual(self.waited(4, 1, 1000), 2000)
        self.assertEqual(self.waited(4, 1, 2000), 302000)

    def test_the_wait_is_of_the_processor_named(self):
        self.assertEqual(self.waited(3, 0, 1000), 0)

    def test_a_line_or_processor_without_a_sample_was_not_kept_waiting(self):
        self.assertEqual(self.waited(50, 1, 1000), 0)
        self.assertEqual(self.waited(3, 2, 1000), 0)

    def test_a_processor_that_started_later_counts_from_nothing(self):
        with open(self.waits, "w", encoding="utf-8") as out:
            out.write("1000 0 5\n2000 1 5 70\n")
        self.assertEqual(self.waited(1, 1, 1000), 70)

    def test_a_line_seen_late_counts_from_before_it_was_there(self):
        # The recorder did not run for two seconds, as on a busy host.
        with open(self.waits, "w", encoding="utf-8") as out:
            out.write("1000 1 0\n2000 1 0\n3000 1 900\n5000 2 900\n")
        self.assertEqual(self.waited(2, 0, 1000), 900)

    def test_threads_that_start_after_the_recorder_are_noted(self):
        machine = """
import threading, time
def run(name):
    with open("/proc/thread-self/comm", "w") as comm:
        comm.write(name)
    time.sleep(1)
for cpu in range(2):
    threading.Thread(target=run, args=("CPU %d/KVM" % cpu,)).start()
    time.sleep(0.4)
"""
        with open(self.log, "w", encoding="utf-8") as out:
            out.write("a line\n")
        with subprocess.Popen([sys.executable, "-I", "-c", machine]) as started:
            result = self.run_tool("record", str(started.pid), self.log, self.waits)
        self.assertEqual(result.returncode, 0, result.stderr)
        with open(self.waits, encoding="utf-8") as text:
            rows = [row.split() for row in text]
        self.assertEqual({row[1] for row in rows}, {"1"})
        self.assertEqual(max(len(row) for row in rows), 4)

    def held(self, cpu, ms, what="was held for {} ms with interrupts on"):
        with open(self.log, "w", encoding="utf-8") as out:
            out.write("smp: 2 cpus\nshell: ready\nwatchdog: cpu %d %s\nend\n"
                      % (cpu, what.format(ms)))
        return self.run_tool("held", self.log, self.waits)

    def test_a_stall_the_host_caused_is_no_fault(self):
        self.assertEqual(self.held(1, 1250).returncode, 0)
        self.assertEqual(
            self.held(1, 1250, "has had interrupts off for {} ms, at rip 0x10").returncode, 0)

    def test_a_stall_the_host_did_not_cause_fails(self):
        result = self.held(1, 1310)
        self.assertEqual(result.returncode, 1)
        self.assertIn("watchdog: cpu 1 was held for 1310 ms", result.stderr)
        self.assertEqual(self.held(0, 1001).returncode, 1)

    def test_a_hang_fails_whatever_the_host_did(self):
        self.assertEqual(
            self.held(1, 1250, "hung with interrupts off for {} ms at rip 0x10").returncode, 1)

    def halts(self, cores, *lines):
        with open(self.log, "w", encoding="utf-8") as out:
            for frames, halt, late, core in lines:
                out.write("chipset: frames %d new 16 halt %d%% blit 0w 0us vpos 9 late %s "
                          "core %d 320x256 lores\n" % (frames, halt, late, core))
        return subprocess.run(["bash", os.path.join(TOOLS, "check_wait_halts.sh"), self.log,
                               str(cores), self.waits], capture_output=True, text=True)

    def halts_on(self, cores, core, late="0 0us", halt=89):
        good = (50, 89, "0 0us", core)
        return self.halts(cores, good, good, (50, halt, late, core), good, good).returncode

    def test_the_program_halts_on_the_one_processor(self):
        self.assertEqual(self.halts_on(1, 0), 0)

    def test_the_program_leaves_the_first_of_several_processors(self):
        self.assertEqual(self.halts_on(4, 1), 0)
        self.assertEqual(self.halts_on(4, 3), 0)
        self.assertEqual(self.halts_on(4, 0), 1)

    def test_a_program_that_spins_fails(self):
        self.assertEqual(self.halts_on(4, 1, halt=49), 1)

    def test_the_first_two_lines_and_a_cut_off_span_do_not_count(self):
        good = (50, 89, "0 0us", 1)
        self.assertEqual(self.halts(4, (50, 0, "0 0us", 0), (50, 0, "9 9us", 0), good, good,
                                    (3, 0, "0 0us", 0)).returncode, 0)
        self.assertEqual(self.halts(4, good, good, good).returncode, 1)

    def test_a_late_wake_fails_unless_the_host_kept_the_processor_waiting(self):
        self.assertEqual(self.halts_on(4, 1, late="2 3165us"), 0)
        self.assertEqual(self.halts_on(4, 1, late="1 301900us"), 1)
        self.assertEqual(self.halts_on(4, 2, late="2 3165us"), 1)

    def test_every_late_wake_needs_its_wait(self):
        self.assertEqual(self.halts_on(4, 1, late="1000 40000us"), 0)
        self.assertEqual(self.halts_on(4, 1, late="1100 40000us"), 1)


# Stands in for adftool: the "disk" is a file whose first line names the
# volume, and the files on it lie in the directory of its name with ".d".
ADFTOOL = """#!/bin/sh
case $1 in
info) read -r name < "$2"; [ -n "$name" ] || exit 1; echo "volume: $name"; echo "type: OFS" ;;
cat) cat "$2.d/$3" ;;
*) exit 1 ;;
esac
"""

HUNK = bytes.fromhex("000003f3000000000000000200000000000000010000004f000001df000003e9")
BCPL = HUNK + bytes.fromhex("0000004f286a0164700c4e952401223c")
NOT_BCPL = HUNK + bytes.fromhex("000004f44e55fda048e73f32307c0004")


class DiskCheck(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="check disk ")
        self.addCleanup(shutil.rmtree, self.dir)
        self.tool = os.path.join(self.dir, "adftool")
        with open(self.tool, "w", encoding="utf-8") as out:
            out.write(ADFTOOL)
        os.chmod(self.tool, 0o755)
        self.disk = os.path.join(self.dir, "a disk.adf")
        with open(self.disk, "w", encoding="utf-8") as out:
            out.write("Workbench 1.3\n")
        os.makedirs(self.disk + ".d/C")
        for name, data in (("Type", BCPL), ("List", BCPL), ("Clock", NOT_BCPL), ("Empty", b"")):
            with open(self.disk + ".d/C/" + name, "wb") as out:
                out.write(data)

    def check(self, *args, disk=None):
        env = dict(os.environ, ADFTOOL=self.tool, DISK=self.disk if disk is None else disk)
        return subprocess.run(["bash", os.path.join(TOOLS, "check_disk.sh"), *args],
                              capture_output=True, text=True, env=env)

    def fails(self, result, *lines):
        self.assertEqual(result.returncode, 1, result.stderr)
        for line in lines:
            self.assertIn(line, result.stderr)

    def test_a_disk_with_the_files_passes(self):
        for args in (["DISK", "a disk", "C/Type", "C/Clock"],
                     ["--bcpl", "--volume", "Workbench 1.3", "DISK", "a disk", "C/Type", "C/List"]):
            result = self.check(*args)
            self.assertEqual((result.returncode, result.stderr), (0, ""))

    def test_missing_files_are_named_with_the_volume_and_the_disk_needed(self):
        self.fails(self.check("DISK", "a Workbench 1.3 disk", "C/Type", "C/Dir", "C/Info"),
                   'the volume "Workbench 1.3" of ' + self.disk,
                   "  not on the disk: C/Dir C/Info\n", "set DISK to a Workbench 1.3 disk\n")

    def test_a_command_that_is_not_bcpl_fails(self):
        self.fails(self.check("--bcpl", "DISK", "a disk", "C/Type", "C/Clock", "C/Empty"),
                   "  not a BCPL command: C/Clock C/Empty\n")

    def test_another_volume_fails(self):
        self.fails(self.check("--volume", "Extras", "DISK", "a disk", "C/Type"),
                   "  the volume is not named Extras\n")

    def test_no_disk_and_an_unreadable_one_fail(self):
        self.fails(self.check("DISK", "a disk", "C/Type", disk=""), "set DISK to a disk\n")
        self.fails(self.check("DISK", "a disk", "C/Type", disk="/no/such"), "not a file: /no/such")
        self.fails(self.check("DISK", "a disk", "C/Type", disk="/dev/null"), "not a file")
        empty = os.path.join(self.dir, "empty")
        with open(empty, "w", encoding="utf-8"):
            pass
        self.fails(self.check("DISK", "a disk", "C/Type", disk=empty), "cannot read " + empty)


if __name__ == "__main__":
    unittest.main()
