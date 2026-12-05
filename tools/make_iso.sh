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

# Builds a bootable CD image from the two disk images. The legacy BIOS entry
# emulates a hard disk holding the BIOS image, with the stage 1 that reads by
# cylinder, head and sector; the UEFI entry holds the EFI system partition.
set -euo pipefail

[[ $# -eq 4 ]] || {
    echo "usage: $0 <iso> <hombre-bios.img> <stage1-cd.bin> <hombre.img>" >&2
    exit 2
}
iso=$1
bios_image=$2
stage1=$3
uefi_image=$4

esp_start_sector=2048
boot_code_bytes=440

work=$(mktemp -d)
cleanup() {
    rm -f "${work:?}/hombre-bios.img" "${work:?}/efi.img"
    rmdir "${work:?}"
}
trap cleanup EXIT

cp "$bios_image" "$work/hombre-bios.img"
dd if="$stage1" of="$work/hombre-bios.img" bs=1 count=$boot_code_bytes conv=notrunc status=none

# A BIOS takes the emulated disk's geometry from the partition entry's CHS
# fields. 64 heads of 32 sectors make 1 MiB cylinders, so the partition ends
# on one and the whole disk can be read: it starts at 2/0/1, ends at 63/63/32.
put_bytes() {
    printf "$2" | dd of="$work/hombre-bios.img" bs=1 seek="$1" conv=notrunc status=none
}
put_bytes 447 '\x00\x01\x02'
put_bytes 451 '\x3f\x20\x3f'

esp_end_sector=$(LC_ALL=C sgdisk -i 1 "$uefi_image" | awk '/^Last sector:/ {print $3}')
dd if="$uefi_image" of="$work/efi.img" bs=512 skip=$esp_start_sector \
    count=$((esp_end_sector - esp_start_sector + 1)) status=none

mkdir -p "$(dirname "$iso")"
xorriso -as mkisofs -quiet -o "$iso" -V HOMBRE \
    -b hombre-bios.img -hard-disk-boot \
    -eltorito-alt-boot -e efi.img -no-emul-boot \
    "$work"
