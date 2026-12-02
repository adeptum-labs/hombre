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

# Builds a 64 MiB GPT disk image with one FAT32 EFI system partition that
# holds the loader as the removable-media boot file and, when given, the
# kernel as KERNEL.ELF in the root directory.
#
# The same image boots a legacy BIOS. The gap between the GPT and the ESP,
# sectors 34 to 2047, is a BIOS boot partition (type EF02) that holds
# stage 2 of the BIOS loader, and stage 1 sits in the boot code of the
# protective MBR, whose 0xEE entry is marked active: some BIOSes boot only
# a disk with an active partition, and UEFI firmware ignores the flag.
# --stage1 and --stage2 name the two stages; without them the partition
# and the boot code stay empty.
set -euo pipefail

usage="usage: $0 [--stage1 <stage1.bin> --stage2 <stage2.bin>] <image> <BOOTX64.EFI> [KERNEL.ELF]"
stage1=
stage2=
while [[ ${1:-} == --* ]]; do
    case $1 in
        --stage1) stage1=${2:?$usage}; shift ;;
        --stage2) stage2=${2:?$usage}; shift ;;
        *) echo "$usage" >&2; exit 2 ;;
    esac
    shift
done
[[ $# -eq 2 || $# -eq 3 ]] || { echo "$usage" >&2; exit 2; }
[[ -z $stage1 && -z $stage2 ]] || [[ -n $stage1 && -n $stage2 ]] || { echo "$usage" >&2; exit 2; }
image=$1
loader=$2
kernel=${3:-}

size_mib=64
partition_start_sector=2048
partition_offset=$((partition_start_sector * 512))
bios_boot_start_sector=34
bios_boot_end_sector=$((partition_start_sector - 1))
# The boot code of an MBR ends where the disk signature starts.
boot_code_bytes=440

if [[ -n $stage1 ]]; then
    [[ $(stat -c %s "$stage1") -le $boot_code_bytes ]] ||
        { echo "$stage1 is larger than $boot_code_bytes bytes" >&2; exit 1; }
    bios_boot_bytes=$(( (bios_boot_end_sector - bios_boot_start_sector + 1) * 512 ))
    [[ $(stat -c %s "$stage2") -le $bios_boot_bytes ]] ||
        { echo "$stage2 does not fit the BIOS boot partition" >&2; exit 1; }
fi

mkdir -p "$(dirname "$image")"
rm -f "$image"
truncate -s ${size_mib}M "$image"
sgdisk -n 1:${partition_start_sector}:0 -t 1:EF00 "$image" > /dev/null
sgdisk -a 1 -n 2:${bios_boot_start_sector}:${bios_boot_end_sector} -t 2:EF02 \
    -c 2:"BIOS boot" "$image" > /dev/null

partition_end_sector=$(LC_ALL=C sgdisk -i 1 "$image" | awk '/^Last sector:/ {print $3}')
partition_sectors=$((partition_end_sector - partition_start_sector + 1))

fat="$image@@$partition_offset"
mformat -i "$fat" -F -T "$partition_sectors" ::
mmd -i "$fat" ::/EFI ::/EFI/BOOT
mcopy -i "$fat" "$loader" ::/EFI/BOOT/BOOTX64.EFI
if [[ -n $kernel ]]; then
    mcopy -i "$fat" "$kernel" ::/KERNEL.ELF
fi

# Written after the last sgdisk call, which rewrites the protective MBR.
if [[ -n $stage1 ]]; then
    dd if="$stage2" of="$image" bs=512 seek=$bios_boot_start_sector conv=notrunc status=none
    dd if="$stage1" of="$image" bs=1 count=$boot_code_bytes conv=notrunc status=none
fi
printf '\x80' | dd of="$image" bs=1 seek=446 conv=notrunc status=none
