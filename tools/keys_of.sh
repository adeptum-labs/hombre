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

# Prints the QEMU key names that type each argument as a line, followed by
# ret, on the Swedish layout boot_check.sh's --keys assumes:
#   tools/keys_of.sh 'list >DH0:l0 LH0: ALL' 'echo hej'
# Letters, digits, space and : > / . - _ are known; anything else stops it.
set -euo pipefail

keys=()
for line in "$@"; do
    for ((i = 0; i < ${#line}; i++)); do
        c=${line:i:1}
        case $c in
        [a-z0-9]) keys+=("$c") ;;
        [A-Z]) keys+=("shift-${c,,}") ;;
        ' ') keys+=(spc) ;;
        ':') keys+=(shift-dot) ;;
        '>') keys+=(shift-less) ;;
        '/') keys+=(shift-7) ;;
        '.') keys+=(dot) ;;
        '-') keys+=(minus) ;;
        '_') keys+=(shift-minus) ;;
        *)
            echo "$0: no key for '$c'" >&2
            exit 1
            ;;
        esac
    done
    keys+=(ret)
done
echo "${keys[*]}"
