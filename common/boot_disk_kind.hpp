/*
 * The Hombre Operating System.
 * Copyright © 2026 Adam Waldenberg and Adeptum AB.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 *
 * Website: https://www.adeptum.se
 * Contact: info@adeptum.se
 */

#pragma once

#include "amiga_fs.hpp"
#include "types.hpp"

namespace hombre {

// What a floppy image in DF0: lets the machine do.
enum class BootDiskKind : u8 {
    Volume,      // a volume dos mounts: the normal boot
    BootBlock,   // no volume, but a boot block an Amiga would run
    NotBootable, // neither
};

struct BootDiskVerdict {
    BootDiskKind kind;
    FsError mount_error;  // FsError::Ok when it mounted, else why it did not
};

// A game loader on a disk that also mounts: its boot code never asks for
// dos.library, and there is no Startup-Sequence for dos to run. The
// Kickstart starts such a disk from the boot block.
inline bool starts_its_own_loader(const u8* image, const AdfVolume& volume) {
    constexpr usize kCode = 12;
    constexpr usize kEnd = 2 * amiga_fs_detail::block_bytes;
    constexpr char kDosName[] = "dos.library";
    constexpr usize kDosNameLength = sizeof kDosName - 1;
    if (!volume.bootblock_checksum_ok || (image[kCode] == 0 && image[kCode + 1] == 0)) {
        return false;
    }
    for (usize at = kCode; at + kDosNameLength <= kEnd; ++at) {
        usize n = 0;
        while (n < kDosNameLength && image[at + n] == static_cast<u8>(kDosName[n])) {
            ++n;
        }
        if (n == kDosNameLength) {
            return false;
        }
    }
    DirEntry startup{};
    return adf_find(volume, "S/Startup-Sequence", startup) == FsError::NotFound;
}

// Mounts the image into volume when it holds one. An image of a floppy's
// size whose first block starts "DOS" and whose boot block checksum holds
// is a boot block disk when it does not mount: a game disk, as the
// Kickstart would boot it. So is a volume that starts its own loader.
inline BootDiskVerdict classify_boot_disk(const u8* image, usize bytes, AdfVolume& volume) {
    const FsError error = adf_mount(image, bytes, volume);
    if (error == FsError::Ok) {
        if (starts_its_own_loader(image, volume)) {
            return {BootDiskKind::BootBlock, error};
        }
        return {BootDiskKind::Volume, FsError::Ok};
    }
    if (error != FsError::ImageSize && image[0] == 'D' && image[1] == 'O' && image[2] == 'S' &&
        amiga_fs_detail::bootblock_sum_ok(image)) {
        return {BootDiskKind::BootBlock, error};
    }
    return {BootDiskKind::NotBootable, error};
}

// What dos has in a floppy drive given the disk. A disk of a floppy's size
// goes in whether or not a file system is on it, as on an Amiga, where
// trackdisk.device and the boot block read it all the same.
enum class DriveDisk : u8 {
    Volume,    // a volume dos mounts
    NotDos,    // a disk dos reads no files from
    Rejected,  // no floppy disk, or one that cannot be read
};

inline constexpr DriveDisk drive_disk(const BootDiskVerdict& verdict) {
    if (verdict.mount_error == FsError::Ok) {
        return DriveDisk::Volume;
    }
    const bool unusable =
        verdict.mount_error == FsError::ImageSize || verdict.mount_error == FsError::Io;
    return unusable ? DriveDisk::Rejected : DriveDisk::NotDos;
}

// DF0: counts as boot priority 5: a bootable hard disk partition with a
// higher priority boots instead.
inline constexpr i32 kDf0BootPriority = 5;

inline constexpr bool hard_disk_boots_before_df0(bool hard_boot, i32 hard_boot_priority) {
    return hard_boot && hard_boot_priority > kDf0BootPriority;
}

// Where the saved theme is read from: the volume the system starts from,
// DF0: or the bootable hard disk partition of the highest priority, chosen
// as dos chooses it; or, when a boot block starts or nothing can boot, the
// first volume that has the file.
enum class ThemeVolume : u8 { Df0, BootHard, FirstWithFile };

inline constexpr ThemeVolume theme_volume(bool df0_volume, bool df0_boot_block, bool hard_boot,
                                          i32 hard_boot_priority) {
    if (df0_volume || df0_boot_block) {
        if (hard_disk_boots_before_df0(hard_boot, hard_boot_priority)) {
            return ThemeVolume::BootHard;
        }
        return df0_volume ? ThemeVolume::Df0 : ThemeVolume::FirstWithFile;
    }
    return hard_boot ? ThemeVolume::BootHard : ThemeVolume::FirstWithFile;
}

// The line that tells the user why DF0: does not start, without the
// "DF0: " prefix and without a newline.
inline const char* boot_disk_reason(const BootDiskVerdict& verdict) {
    if (verdict.kind == BootDiskKind::BootBlock) {
        return verdict.mount_error == FsError::Ok ? "a boot block disk"
                                                  : "a boot block disk with no file system";
    }
    return fs_error_name(verdict.mount_error);
}

}