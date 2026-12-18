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
# kernel as KERNEL.ELF in the root directory. Extra paths after it are
# copied into the root under their base names. With --firmware, the files
# that directory's SHA256SUMS names and the AX200 driver's notices go into
# /firmware. Each --archive DEV PATH puts the archive file at PATH in
# /ARCHIVES/DEV/, where DEV is an archive device such as LH0 or LZ1; the
# image grows to hold them.
set -euo pipefail

firmware=''
archive_devices=()
archive_files=()
archive_bytes=0
fat_illegal='"*:<>?\\|'
while [[ ${1:-} == --firmware || ${1:-} == --archive ]]; do
    if [[ $1 == --firmware ]]; then
        firmware=${2:?--firmware needs a directory}
        shift 2
        continue
    fi
    device=${2:?--archive needs a device and a file}
    file=${3:?--archive needs a device and a file}
    [[ $device =~ ^L[HZ][0-9]+$ ]] || {
        echo "$0: --archive device must be LH<n> or LZ<n>, not '$device'" >&2
        exit 2
    }
    [[ -f $file ]] || {
        echo "$0: archive file '$file' does not exist" >&2
        exit 2
    }
    name=${file##*/}
    # What FAT cannot hold in a name.
    if [[ $name == *[$fat_illegal]* ]]; then
        echo "$0: archive file name '$name' has a character FAT cannot hold" >&2
        exit 2
    fi
    archive_devices+=("$device")
    archive_files+=("$file")
    archive_bytes=$((archive_bytes + $(stat -c %s -- "$file")))
    shift 3
done

[[ $# -ge 2 ]] || {
    echo "usage: $0 [--firmware <dir>] [--archive <DEV> <file>]... <image> <BOOTX64.EFI> [KERNEL.ELF] [DISK...]" >&2
    exit 2
}
image=$1
loader=$2
shift 2
kernel=''
if [[ $# -gt 0 ]]; then
    kernel=$1
    shift
fi

# 64 MiB, the archives rounded up to whole MiB, and room for the FAT.
size_mib=64
if [[ ${#archive_devices[@]} -gt 0 ]]; then
    size_mib=$((64 + (archive_bytes + 1048575) / 1048576 + 8))
fi
partition_start_sector=2048
partition_offset=$((partition_start_sector * 512))

mkdir -p "$(dirname "$image")"
rm -f "$image"
truncate -s ${size_mib}M "$image"
sgdisk -n 1:${partition_start_sector}:0 -t 1:EF00 "$image" > /dev/null

partition_end_sector=$(LC_ALL=C sgdisk -i 1 "$image" | awk '/^Last sector:/ {print $3}')
partition_sectors=$((partition_end_sector - partition_start_sector + 1))

fat="$image@@$partition_offset"
mformat -i "$fat" -F -T "$partition_sectors" ::
mmd -i "$fat" ::/EFI ::/EFI/BOOT
mcopy -i "$fat" "$loader" ::/EFI/BOOT/BOOTX64.EFI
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
if [[ ${#archive_devices[@]} -gt 0 ]]; then
    mmd -i "$fat" ::/ARCHIVES
fi
for i in "${!archive_devices[@]}"; do
    device=${archive_devices[$i]}
    file=${archive_files[$i]}
    mmd -i "$fat" "::/ARCHIVES/$device"
    mcopy -i "$fat" -- "$file" "::/ARCHIVES/$device/${file##*/}"
done
