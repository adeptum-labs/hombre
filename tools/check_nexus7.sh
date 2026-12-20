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

# Plays a demo that lives in an LHA archive: boots <image> with the
# Workbench disk <disk>, chooses the AGA chip set and the 68020 on F12
# and restarts, types the command <command>, takes a screenshot every few
# seconds into <shot-dir> and fails when the later shots are one flat
# colour, as a demo that never started leaves the screen. MAX_SPEED=1 also
# ticks both maximum speed boxes on the Hardware tab, so the demo runs as
# fast as the host; without it it runs at an A1200's speed.
#
#   tools/check_nexus7.sh <image> <disk> <shot-dir> <command> [boot_check args]
set -euo pipefail

image=${1:?image} disk=${2:?disk} shots=${3:?shot directory} command=${4:?command}
shift 4
build=${HOMBRE_BUILD:-build}
mkdir -p "$shots"

pick_keys="f12 4 right right down 1 r y"
speed_line="m68k: speed of an A1200"
if [[ ${MAX_SPEED:-} == 1 ]]; then
    pick_keys="f12 4 right right down s shift-s 1 r y"
    speed_line="m68k: speed maximum"
fi

step="mouse_move 0 0;mouse_move 0 0"
wait_1s="$step;$step"
list=""
t=0
for d in ${SHOT_TIMES:-5 5 10 10 20 20 20 20 20 20}; do
    wait=""
    for ((i = 0; i < d; i++)); do wait="$wait;$wait_1s"; done
    t=$((t + d))
    list="$list$wait;screendump $shots/t$(printf %03d $t).ppm"
done

keys=$(tools/keys_of.sh "$command")
type_cmd=""
for k in $keys; do type_cmd="$type_cmd;sendkey $k"; done
type_cmd=${type_cmd#;}

# The demo has no end to wait for, so boot_check ends by its timeout, which
# covers the last screenshot, and the log is read for what must have been
# there.
timeout=$((t + ${EXTRA_SECONDS:-120}))
set +e
HOMBRE_BUILD=$build tools/boot_check.sh --image "$image" --disk "$disk" \
    --timeout "${TIMEOUT:-$timeout}" --keys "$pick_keys" \
    --hmp-after "warm: started by a restart" "$step" \
    --hmp-after "shell: ready" "$type_cmd$list" \
    "$@" --after "warm: restart" "m68k: chip set AGA" "never-in-the-log"
set -e

log=$build/serial.log
status=0
for line in "archive: LH0: mounted" "m68k: processor 68020, as chosen" \
        "m68k: chip set AGA" "m68k: running $command" "$speed_line"; do
    grep -qF -- "$line" "$log" || { echo "check_nexus7: missing '$line'" >&2; status=1; }
done
for line in "panic:" "CRC error" "unimplemented LVO"; do
    ! grep -qF -- "$line" "$log" || { echo "check_nexus7: found '$line'" >&2; status=1; }
done
[[ $status -eq 0 ]] || exit 1

# The demo draws many colours; a command prompt or a black screen far fewer.
python3 -I -c 'import sys; sys.path.insert(0, "tools"); import ppm_flat; sys.argv = ["ppm_flat"] + sys.argv[1:]; sys.exit(ppm_flat.main())' \
    "$(ls "$shots"/t*.ppm | tail -n 1)" "${MIN_COLOURS:-12}"
