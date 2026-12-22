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

# Boots <image> with the Toki boot block disk <disk>, with the default chip
# set, processor and floppy speed: the cracktro's scroller has to draw
# cleanly, pressing space has to start the game and its intro picture, and
# the serial log has to be free of panics. The screenshots land in
# <shot-dir>. MAX_SPEED=1 attaches the maximum speed prefs hard disk named
# by MAX_SPEED_HDF, so the game runs as fast as the host; without it it runs
# at an A500's speed.
#
#   tools/check_toki.sh <image> <disk> <shot-dir>
set -euo pipefail

image=${1:?image} disk=${2:?disk} shots=${3:?shot directory}
build=${HOMBRE_BUILD:-build}
mkdir -p "$shots"

hdf_args=()
if [[ ${MAX_SPEED:-} == 1 ]]; then
    hdf_args=(--hdf "${MAX_SPEED_HDF:?MAX_SPEED_HDF}")
fi

cracktro_seconds=${CRACKTRO_SECONDS:-12}
shot_count=${SHOT_COUNT:-6}
game_seconds=${GAME_SECONDS:-25}
max_isolated=${MAX_ISOLATED:-4}
min_colours=${MIN_COLOURS:-12}

# Each monitor command waits 0.25 s; two mouse moves make half a second.
step="mouse_move 0 0;mouse_move 0 0"
wait_1s="$step;$step"
list=""
for ((i = 0; i < cracktro_seconds; i++)); do list="$list;$wait_1s"; done
for ((i = 1; i <= shot_count; i++)); do
    if ((i > 1)); then list="$list;$step"; fi
    list="$list;screendump $shots/cracktro-$(printf %02d "$i").ppm"
done
list="$list;sendkey spc 200"
for ((i = 0; i < game_seconds; i++)); do list="$list;$wait_1s"; done
list="$list;screendump $shots/game.ppm"
list=${list#;}

# The screenshots are 640x512, whose rows hold the scroller at 368..407.
# The game has no end to wait for, so boot_check ends by its timeout,
# which covers the last screenshot.
timeout=$((cracktro_seconds + game_seconds + ${EXTRA_SECONDS:-120}))
set +e
HOMBRE_BUILD=$build tools/boot_check.sh --image "$image" --disk "$disk" \
    "${hdf_args[@]}" --timeout "${TIMEOUT:-$timeout}" --res 640x512 \
    --hmp-after "disk: a boot block disk with no file system" "$list" \
    "disk: a boot block disk with no file system" "never-in-the-log"
set -e

for shot in "$shots"/cracktro-*.ppm; do
    if [[ ! -f $shot ]]; then
        echo "check_toki: step 1: no cracktro screenshots in $shots" >&2
        exit 1
    fi
    # Host rows 368..407 are the 20 Amiga rows of the scroller.
    if ! python3 -I tools/ppm_isolated.py "$shot" 368 408 "$max_isolated"; then
        echo "check_toki: step 1: $shot has isolated scroller pixels" >&2
        exit 1
    fi
done

game_shot=$shots/game.ppm
if ! python3 -I -c 'import sys; sys.path.insert(0, "tools"); import ppm_flat; sys.argv = ["ppm_flat"] + sys.argv[1:]; sys.exit(ppm_flat.main())' \
        "$game_shot" "$min_colours"; then
    echo "check_toki: step 2: $game_shot has fewer than $min_colours colours" >&2
    exit 1
fi

# Space has to have left the cracktro, whose text stands still while its
# logo and scroller move. The game's picture can be of any size.
if ! python3 -I -c 'import sys; sys.path.insert(0, "tools"); import ppm_moved; sys.argv = ["ppm_moved"] + sys.argv[1:]; sys.exit(ppm_moved.main())' \
        "$game_shot" "$shots"/cracktro-*.ppm; then
    echo "check_toki: step 2: the cracktro is still up after space" >&2
    exit 1
fi
log=$build/serial.log
if grep -qF -- "panic:" "$log"; then
    echo "check_toki: step 3: panic in $log" >&2
    exit 1
fi
if [[ ${MAX_SPEED:-} == 1 ]]; then
    speed_line="m68k: speed maximum"
else
    speed_line="m68k: speed of an A500"
fi
if ! grep -qF -- "$speed_line" "$log"; then
    echo "check_toki: step 3: no \"$speed_line\" in $log" >&2
    exit 1
fi
