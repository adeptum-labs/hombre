#!/usr/bin/env bash
# The Hombre Operating System.
# Copyright © 2026 Adam Waldenberg and Adeptum AB.
#
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Succeeds when the system's lock was taken no more often a second than the
# bound between the first and the last time the monitor told of it in the log.
# The time is the machine's own, as the monitor's line gives it, so a loaded
# host does not change the figure much.

set -euo pipefail

if [[ $# -ne 2 || ! $2 =~ ^[0-9]+$ ]]; then
    echo "usage: $0 <log> <takes a second>" >&2
    exit 2
fi

awk -v bound="$2" '
    /^monitor: lock taken / {
        at = $(NF - 1)
        if (!seen++) {
            first_takes = $4
            first_at = at
        }
        takes = $4
        last_at = at
    }
    END {
        if (seen < 2 || last_at <= first_at) {
            print "lock_rate: the log has no two times to compare" > "/dev/stderr"
            exit 1
        }
        rate = int((takes - first_takes) * 1000 / (last_at - first_at))
        printf "lock_rate: %d takes a second over %d ms, bound %d\n", \
            rate, last_at - first_at, bound
        exit rate > bound
    }
' "$1"
