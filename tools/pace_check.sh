#!/usr/bin/env bash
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

# pace_check.sh <step> <boot_check.sh argument>...
#
# Boots one step of make check-pacing with tools/boot_check.sh. pacetest
# judges the speed by vertical sync ticks and by seeing the beam on one line
# of 64 us in each frame, so a host that holds the machine up now and then
# fails a build that is paced right. A wrong speed is wrong in every boot: a
# step whose counts are out of range is booted again, and fails when they are
# in each of three boots. Every count out of range is reported, and any other
# failure is final at once.
set -euo pipefail

[[ $# -ge 2 ]] || { echo "usage: $0 <step> <boot_check.sh argument>..." >&2; exit 2; }
step=$1
shift

tools_dir="$(dirname "$0")"
build_dir=${HOMBRE_BUILD:-"$tools_dir/../build"}
serial_log=$build_dir/serial.log
# pacetest returns 20 for counts out of its machine's range.
out_of_range="m68k: C:pacetest returned 20"
boots=3

for ((boot = 1; boot <= boots; ++boot)); do
    [[ ! -e $serial_log ]] || : > "$serial_log"
    status=0
    "$tools_dir/boot_check.sh" --absent "$out_of_range" "$@" || status=$?
    ((status != 0)) || exit 0
    grep -qaF -- "$out_of_range" "$serial_log" 2> /dev/null || exit "$status"
    ! grep -qaF 'panic:' "$serial_log" || exit "$status"
    counts=$(grep -aoE 'pacetest: [0-9]+ ticks, [0-9]+ steps' "$serial_log" | tail -1) || true
    echo "pace_check: $step: ${counts#pacetest: } out of range, boot $boot of $boots" >&2
done
exit 1
