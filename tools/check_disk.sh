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

# Checks that the disk a boot check was given holds what the check runs, so
# a wrong disk fails before the boot and not by its missing markers.
#
#   check_disk.sh [--volume <name>] [--bcpl] <variable> <what> <file>...
#
# <variable> names the environment variable with the disk's path, <what>
# says which disk the check needs, and each <file> is a path on the disk.
# --volume asks for the volume's name too, and --bcpl for files that are
# BCPL commands. ADFTOOL is the adftool to read the disk with.
set -euo pipefail

usage="usage: $0 [--volume <name>] [--bcpl] <variable> <what> <file>..."
volume=
bcpl=0
while [[ ${1-} == --* ]]; do
    case $1 in
    --volume)
        [[ $# -ge 2 ]] || { echo "$usage" >&2; exit 2; }
        volume=$2
        shift 2
        ;;
    --bcpl)
        bcpl=1
        shift
        ;;
    *)
        echo "$usage" >&2
        exit 2
        ;;
    esac
done
[[ $# -ge 3 ]] || { echo "$usage" >&2; exit 2; }
variable=$1
what=$2
shift 2
disk=${!variable-}
adftool=${ADFTOOL:-$(dirname -- "$0")/../build/tools/adftool}

[[ -n $disk ]] || { echo "set $variable to $what" >&2; exit 1; }
[[ -f $disk ]] || { echo "$variable: not a file: $disk; set it to $what" >&2; exit 1; }
if ! info=$("$adftool" info "$disk"); then
    echo "$variable: cannot read $disk; set it to $what" >&2
    exit 1
fi
name=$(sed -n 's/^volume: //p' <<< "$info")

tmp=$(mktemp -d)
trap 'rm -f -- "$tmp/disk" "$tmp/file"; rmdir -- "$tmp"' EXIT
# A DMS archive is unpacked once, not for every file. Other images fail here
# and are read as they are.
image=$disk
if "$adftool" unpack "$disk" "$tmp/disk" 2> /dev/null; then
    image=$tmp/disk
fi

missing=()
other=()
for file in "$@"; do
    if ! "$adftool" cat "$image" "$file" > "$tmp/file" 2> /dev/null; then
        missing+=("$file")
    # The instructions every BCPL command of AmigaDOS 1.x begins with, after
    # the hunk header and the length of its first section.
    elif ((bcpl)) && [[ $(od -An -v -tx1 -N64 "$tmp/file" | tr -d ' \n') != *286a0164700c4e95* ]]; then
        other+=("$file")
    fi
done

faults=()
if [[ -n $volume && $name != "$volume" ]]; then
    faults+=("  the volume is not named $volume")
fi
if ((${#missing[@]})); then
    faults+=("  not on the disk: ${missing[*]}")
fi
if ((${#other[@]})); then
    faults+=("  not a BCPL command: ${other[*]}")
fi
if ((${#faults[@]})); then
    {
        echo "$variable: the volume \"$name\" of $disk is the wrong disk"
        printf '%s\n' "${faults[@]}"
        echo "set $variable to $what"
    } >&2
    exit 1
fi
