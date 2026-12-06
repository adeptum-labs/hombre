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

# Builds the image of a USB stick as a PC formats one: an MBR with one FAT
# partition from sector 2048, FAT32 (type 0x0C) in 40 MiB or FAT16 (type
# 0x0E) in 16 MiB. Each FILE=PATH argument copies FILE to PATH on the
# volume, making its directories. The same inputs always give the same
# bytes: the volume's serial number is fixed and mtools dates everything
# by SOURCE_DATE_EPOCH.
set -euo pipefail

[[ $# -ge 2 && ( $2 == fat16 || $2 == fat32 ) ]] || {
    echo "usage: $0 <image> fat16|fat32 [FILE=PATH...]" >&2
    exit 2
}
image=$1
kind=$2
shift 2

# 2026-01-01, within the dates FAT keeps.
export SOURCE_DATE_EPOCH=1767225600
start=2048
if [[ $kind == fat32 ]]; then
    size_mib=40
    type=c
    format_args=(-F -c 1)
else
    size_mib=16
    type=e
    format_args=(-c 4)
fi
sectors=$((size_mib * 2048 - start))

mkdir -p "$(dirname "$image")"
rm -f "$image"
truncate -s ${size_mib}M "$image"
printf 'label: dos\nlabel-id: 0x484f4d42\n%d,%d,%s\n' "$start" "$sectors" "$type" |
    sfdisk -q "$image"

fat="$image@@$((start * 512))"
mformat -i "$fat" "${format_args[@]}" -H "$start" -T "$sectors" -N 484f4d42 -v HOMBRE ::
for spec in "$@"; do
    file=${spec%%=*}
    path=${spec#*=}
    dir=
    rest=$path
    while [[ $rest == */* ]]; do
        dir+=/${rest%%/*}
        rest=${rest#*/}
        mmd -i "$fat" "::$dir" 2> /dev/null || true
    done
    mcopy -i "$fat" "$file" "::/$path"
done
