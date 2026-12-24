#!/usr/bin/env bash
# The Hombre Operating System.
# Copyright © 2026 Adam Waldenberg and Adeptum AB.
#
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Succeeds when each of the chipset lines after the first two shows the
# program's core halted at least half the time, on core 0 and with no late
# wake. Prints the offending line and exits 1 otherwise.

set -euo pipefail

if [[ $# -ne 1 ]]; then
    echo "usage: $0 <log>" >&2
    exit 2
fi

awk '
    /^chipset:/ {
        if (++seen <= 2) {
            next
        }
        # The program ended as a span began: too few frames to judge by.
        if ($3 < 10) {
            next
        }
        if ($0 !~ / core 0( |$)/ || $0 !~ / late 0( |$)/) {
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
        printf "check_wait_halts: %d chipset lines halted\n", halted
    }
' "$1"
