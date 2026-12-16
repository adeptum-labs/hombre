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


# Builds a 64 MiB disk image that a legacy BIOS boots: an MBR whose boot
# code is stage 1 of the BIOS loader and whose one partition, active and of
# type 0x0C, is a FAT32 volume. Stage 2 lies in that volume's reserved
# sectors from sector 32 (bios/layout.h), past the boot sector, the FSInfo
# sector and their backups, and the kernel, when given, is KERNEL.ELF in its
# root directory. Extra paths after it are copied into the root under their
# base names. With --firmware, the files that directory's SHA256SUMS names
# and the AX200 driver's notices go into /firmware. With --efi, the UEFI
# loader is copied to /EFI/BOOT/BOOTX64.EFI so that the one image boots under
# either firmware.
set -euo pipefail

firmware=''
efi=''
while [[ $# -gt 0 ]]; do
    case $1 in
    --firmware)
        firmware=${2:?--firmware needs a directory}
        shift 2
        ;;
    --efi)
        efi=${2:?--efi needs a loader}
        shift 2
        ;;
    *)
        break
        ;;
    esac
done

usage="usage: $0 [--firmware <dir>] [--efi <BOOTX64.EFI>] <image> <stage1.bin> <stage2.bin> [KERNEL.ELF] [DISK...]"
[[ $# -ge 3 ]] || { echo "$usage" >&2; exit 2; }
image=$1
stage1=$2
stage2=$3
shift 3
kernel=''
if [[ $# -gt 0 ]]; then
    kernel=$1
    shift
fi

size_mib=64
partition_start_sector=2048
partition_offset=$((partition_start_sector * 512))
# Stage 2 starts at this sector of the partition; the reserved sectors end
# at reserved_sectors, the most mformat makes, which leaves stage 2 room for
# 111 KiB.
stage2_sector=32
reserved_sectors=255
# The boot code of an MBR ends where the disk signature starts.
boot_code_bytes=440

[[ $(stat -c %s "$stage1") -le $boot_code_bytes ]] ||
    { echo "$stage1 is larger than $boot_code_bytes bytes" >&2; exit 1; }
[[ $(stat -c %s "$stage2") -le $(( (reserved_sectors - stage2_sector) * 512 )) ]] ||
    { echo "$stage2 does not fit the reserved sectors" >&2; exit 1; }

mkdir -p "$(dirname "$image")"
rm -f "$image"
truncate -s ${size_mib}M "$image"
printf 'label: dos\nstart=%d, type=c, bootable\n' "$partition_start_sector" |
    sfdisk --quiet "$image"

partition_sectors=$(( size_mib * 2048 - partition_start_sector ))
fat="$image@@$partition_offset"
mformat -i "$fat" -F -R "$reserved_sectors" -T "$partition_sectors" ::
if [[ -n $efi ]]; then
    mmd -i "$fat" ::/EFI ::/EFI/BOOT
    mcopy -i "$fat" "$efi" ::/EFI/BOOT/BOOTX64.EFI
fi
if [[ -n $kernel ]]; then
    mcopy -i "$fat" "$kernel" ::/KERNEL.ELF
fi
if [[ -n $firmware ]]; then
    mmd -i "$fat" ::/firmware
    while read -r _ name; do
        mcopy -i "$fat" "$firmware/$name" ::/firmware/
    done < "$firmware/SHA256SUMS"
    mcopy -i "$fat" "$(dirname "$0")/../third_party/openbsd/NOTICE.iwx" \
        ::/firmware/
fi
for disk in "$@"; do
    mcopy -i "$fat" "$disk" "::/${disk##*/}"
done

dd if="$stage2" of="$image" bs=512 seek=$((partition_start_sector + stage2_sector)) \
    conv=notrunc status=none
dd if="$stage1" of="$image" bs=1 count=$boot_code_bytes conv=notrunc status=none
