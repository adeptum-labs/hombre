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
"""How long the host kept the processors of a QEMU machine from running.

A processor of the machine is a thread of QEMU's, and the kernel under it
counts the time each thread was ready to run and had no processor to run on.
While that is so the machine's processor stands still whatever runs on it, and
a timer that ends or a tick that falls due then is taken late.

  host_waits.py record <pid> <log> <waits>
      notes those times of the QEMU <pid> in the file <waits> until it ends,
      beside how many lines its serial log <log> has. QEMU has to name its
      threads (-name debug-threads=on).
  host_waits.py waited <waits> <line> <cpu> <ms>
      prints for how many microseconds processor <cpu> was kept waiting in
      the last <ms> milliseconds before line <line> of the log was there.
  host_waits.py held <log> <waits>
      fails when the kernel's watchdog tells of a processor that was silent
      for longer than the host accounts for.
"""
import os
import re
import sys
import time

SAMPLE_SECONDS = 0.05

# The kernel tells of a processor from this long a silence on.
TOLD_MS = 1000

# A line may reach the log this long after what it tells of.
LOG_DELAY_MS = 500


def processor_waits(pid):
    """The microseconds each processor's thread has waited so far."""
    waits = {}
    tasks = "/proc/%d/task" % pid
    for thread in os.listdir(tasks):
        try:
            with open("%s/%s/comm" % (tasks, thread), encoding="utf-8") as comm:
                name = re.match(r"CPU (\d+)/", comm.read())
            if name:
                with open("%s/%s/schedstat" % (tasks, thread), encoding="utf-8") as stat:
                    waits[int(name.group(1))] = int(stat.read().split()[1]) // 1000
        except OSError:
            continue  # it ended
    return [waits.get(cpu, 0) for cpu in range(max(waits, default=-1) + 1)]


def record(pid, log_path, out_path):
    lines = 0
    waits = []
    with open(log_path, "rb") as log, open(out_path, "w", encoding="utf-8") as out:
        while True:
            # The lines first: what held a processor up before a line was
            # written is then in the times beside it.
            lines += log.read().count(b"\n")
            now = time.monotonic()
            # The threads anew each time: QEMU starts one after the other.
            # A QEMU that ended has none left, though its parent may not have
            # taken note of its end yet.
            started = bool(waits)
            try:
                waits = processor_waits(pid)
            except OSError:
                return
            if started and not waits:
                return
            if waits:
                print(int(now * 1000), lines, *waits, file=out, flush=True)
            time.sleep(SAMPLE_SECONDS)


def waited(waits_path, line, cpu, span_ms):
    """The wait of cpu in the span that ends as the log has the line, 0 for
    one that is in no sample. The line came at some time after the last sample
    without it, long after where a busy host did not run the recorder."""
    def wait_in(row):
        return row[cpu + 2] if cpu + 2 < len(row) else 0

    with open(waits_path, encoding="utf-8") as text:
        samples = [[int(field) for field in row.split()] for row in text]
    end = next((row for row in samples if row[1] >= line), None)
    if end is None:
        return 0
    without = [row for row in samples if row[1] < line]
    start = (without[-1] if without else samples[0])[0] - span_ms
    before = [row for row in samples if row[0] <= start]
    return max(0, wait_in(end) - wait_in(before[-1] if before else samples[0]))


def held(log_path, waits_path):
    """The watchdog's lines that the host's waits leave a silence worth
    telling of, or that tell of a hang."""
    faults = []
    with open(log_path, encoding="utf-8", errors="replace") as log:
        for number, line in enumerate(log, 1):
            if "watchdog:" not in line:
                continue
            told = re.search(r"watchdog: cpu (\d+) (?:was held|has had interrupts off)"
                             r" for (\d+) ms", line)
            if told:
                cpu, silent = int(told.group(1)), int(told.group(2))
                kept = waited(waits_path, number, cpu, silent + LOG_DELAY_MS) // 1000
                if silent - kept < TOLD_MS:
                    print("host_waits: the host kept cpu %d waiting for %d ms: %s"
                          % (cpu, kept, line.strip()))
                    continue
            faults.append(line.strip())
    return faults


def main(args):
    if len(args) == 4 and args[0] == "record":
        record(int(args[1]), args[2], args[3])
    elif len(args) == 5 and args[0] == "waited":
        print(waited(args[1], int(args[2]), int(args[3]), int(args[4])))
    elif len(args) == 3 and args[0] == "held":
        faults = held(args[1], args[2])
        for line in faults:
            print("host_waits: not the host's doing: " + line, file=sys.stderr)
        return 1 if faults else 0
    else:
        print(__doc__, file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
