#!/usr/bin/env bash
# The Hombre Operating System.
# Copyright © 2026 Adam Waldenberg and Adeptum AB.
#
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Succeeds when each of the chipset lines after the first two shows the
# program's core halted at least half the time and with no late wake: core 0
# where the machine has one processor, another where it has more, since core
# 0's tick draws the picture. Prints the offending line and exits 1
# otherwise.
#
# A wake is late too when the host did not run the processor as its timer
# ended. boot_check.sh --host-waits noted in <waits> how long the host kept
# each one waiting, and a line that this accounts for passes.

set -euo pipefail

if [[ $# -ne 3 ]]; then
    echo "usage: $0 <log> <processors> <waits>" >&2
    exit 2
fi
tools_dir=$(dirname "$0")

# Prints a line of its own for each chipset line with late wakes: its number
# in the log, the core, the late wakes and the microseconds of the latest.
late=$(awk -v processors="$2" '
    /^chipset:/ {
        if (++seen <= 2) {
            next
        }
        # The program ended as a span began: too few frames to judge by.
        if ($3 < 10) {
            next
        }
        core = match($0, / core -?[0-9]+/) ? substr($0, RSTART + 6, RLENGTH - 6) + 0 : -1
        if (processors > 1 ? core < 1 : core != 0) {
            print $0 > "/dev/stderr"
            failed = 1
            exit 1
        }
        if (!match($0, / halt [0-9]+%/) ||
            substr($0, RSTART + 6, RLENGTH - 7) + 0 < 50) {
            print $0 > "/dev/stderr"
            failed = 1
            exit 1
        }
        if (!match($0, / late [0-9]+ [0-9]+us/)) {
            print $0 > "/dev/stderr"
            failed = 1
            exit 1
        }
        split(substr($0, RSTART + 1, RLENGTH - 3), wakes, " ")
        if (wakes[2] + 0 != 0) {
            print NR, core, wakes[2], wakes[3]
        }
        ++halted
    }
    END {
        if (failed) {
            exit 1
        }
        if (halted < 2) {
            print "check_wait_halts: fewer than two chipset lines after the first two" > "/dev/stderr"
            exit 1
        }
        printf "check_wait_halts: %d chipset lines halted\n", halted > "/dev/stderr"
    }
' "$1")

# The timer ends 250 us before what a wake is for (kIdleWakeMarginUs), so
# each late one takes a wait of more than that. A span is a second, and its
# line may reach the log half a second later.
while read -r line core count latest; do
    [[ -n $line ]] || continue
    waited=$(python3 -I "$tools_dir/host_waits.py" waited "$3" "$line" "$core" 1500)
    if ((waited < latest + count * 250)); then
        sed -n "${line}p" "$1" >&2
        echo "check_wait_halts: the host kept core $core waiting for $waited us only" >&2
        exit 1
    fi
    echo "check_wait_halts: $count late wakes, up to $latest us: the host kept core $core" \
         "waiting for $waited us"
done <<< "$late"
