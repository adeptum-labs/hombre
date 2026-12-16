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

#include "boot_disk_kind.hpp"
#include "check.hpp"
#include "ofs_writer.hpp"

#include <cstring>
#include <vector>

using namespace hombre;

namespace {

constexpr usize kDisk = 901120;
constexpr usize kBlock = 512;
constexpr u32 kBlockLongs = 128;

void set32(std::vector<u8>& image, usize offset, u32 value) {
    image[offset] = static_cast<u8>(value >> 24);
    image[offset + 1] = static_cast<u8>(value >> 16);
    image[offset + 2] = static_cast<u8>(value >> 8);
    image[offset + 3] = static_cast<u8>(value);
}

u32 get32(const std::vector<u8>& image, usize offset) {
    return (u32{image[offset]} << 24) | (u32{image[offset + 1]} << 16) |
           (u32{image[offset + 2]} << 8) | u32{image[offset + 3]};
}

// Both blocks, the stored sum counted as zero, with the carry brought round.
void fix_bootblock_sum(std::vector<u8>& image) {
    u32 sum = 0;
    for (u32 i = 0; i < 2 * kBlockLongs; ++i) {
        if (i == 1) {
            continue;
        }
        const u32 value = get32(image, i * 4);
        if (0xFFFFFFFFu - sum < value) {
            ++sum;
        }
        sum += value;
    }
    set32(image, 4, ~sum);
}

// The first block of a game disk: "DOS", and no file system behind it.
std::vector<u8> bootblock_image() {
    std::vector<u8> image(kDisk, 0);
    image[0] = 'D';
    image[1] = 'O';
    image[2] = 'S';
    image[3] = 0;
    fix_bootblock_sum(image);
    return image;
}

BootDiskVerdict classify(const std::vector<u8>& image) {
    AdfVolume volume{};
    return classify_boot_disk(image.data(), image.size(), volume);
}

void a_formatted_image_is_a_volume() {
    const std::vector<u8> image = build_adf("Work", false, {});
    const BootDiskVerdict verdict = classify(image);
    CHECK(verdict.kind == BootDiskKind::Volume);
    CHECK_EQ(verdict.mount_error, FsError::Ok);
}

void a_dos_boot_block_without_a_volume_is_a_boot_block_disk() {
    const BootDiskVerdict verdict = classify(bootblock_image());
    CHECK(verdict.kind == BootDiskKind::BootBlock);
    // The mounted root is all zero: its checksum holds, its header type does not.
    CHECK_EQ(verdict.mount_error, FsError::BadBlock);
}

// Puts boot code on a formatted disk, as a game's loader or Install would.
std::vector<u8> booting_volume(const char* code,
                               const std::vector<AdfFile>& files) {
    std::vector<u8> image = build_adf("Empty", false, files);
    std::memcpy(image.data() + 12, code, std::strlen(code));
    fix_bootblock_sum(image);
    return image;
}

void a_loader_on_an_empty_volume_is_a_boot_block_disk() {
    const BootDiskVerdict verdict = classify(booting_volume("loader", {}));
    CHECK(verdict.kind == BootDiskKind::BootBlock);
    CHECK_EQ(verdict.mount_error, FsError::Ok);
    CHECK(drive_disk(verdict) == DriveDisk::Volume);
    CHECK(std::strcmp(boot_disk_reason(verdict), "a boot block disk") == 0);
}

void an_installed_disk_stays_a_volume() {
    const BootDiskVerdict verdict = classify(booting_volume("Cz dos.library", {}));
    CHECK(verdict.kind == BootDiskKind::Volume);
}

void a_disk_with_a_startup_sequence_stays_a_volume() {
    const BootDiskVerdict verdict =
        classify(booting_volume("virus killer", {{"S/Startup-Sequence", {'e', 'c', 'h', 'o', '\n'}}}));
    CHECK(verdict.kind == BootDiskKind::Volume);
}

void a_changed_boot_block_is_not_bootable() {
    std::vector<u8> image = bootblock_image();
    image[100] ^= 0x55;
    const BootDiskVerdict verdict = classify(image);
    CHECK(verdict.kind == BootDiskKind::NotBootable);
    CHECK_EQ(verdict.mount_error, FsError::BadBlock);
}

void a_damaged_root_keeps_its_mount_error() {
    std::vector<u8> image = build_adf("Work", false, {});
    image[880 * kBlock] ^= 0x01;
    const BootDiskVerdict verdict = classify(image);
    CHECK(verdict.kind == BootDiskKind::BootBlock);
    CHECK_EQ(verdict.mount_error, FsError::BadChecksum);
}

void kickstart_bytes_are_not_a_dos_disk() {
    std::vector<u8> image(kDisk, 0);
    image[0] = 'K';
    image[1] = 'I';
    image[2] = 'C';
    image[3] = 'K';
    const BootDiskVerdict verdict = classify(image);
    CHECK(verdict.kind == BootDiskKind::NotBootable);
    CHECK_EQ(verdict.mount_error, FsError::NotDos);
}

void a_short_image_is_not_read_past_its_end() {
    // The size check keeps the boot block checksum from reading past the end.
    std::vector<u8> image(1000, 0);
    image[0] = 'D';
    image[1] = 'O';
    image[2] = 'S';
    const BootDiskVerdict verdict = classify(image);
    CHECK(verdict.kind == BootDiskKind::NotBootable);
    CHECK_EQ(verdict.mount_error, FsError::ImageSize);
}

DriveDisk drive_takes(const std::vector<u8>& image) {
    return drive_disk(classify(image));
}

// A disk of a floppy's size stays in its drive: without a file system dos
// has it as a disk it cannot read. Only an image that is no floppy at all,
// or one that cannot be read, is turned away.
void a_disk_without_a_volume_goes_in_the_drive() {
    CHECK(drive_takes(build_adf("Work", false, {})) == DriveDisk::Volume);
    // A game disk: a "DOS" boot block and no root block.
    CHECK(drive_takes(bootblock_image()) == DriveDisk::NotDos);
    std::vector<u8> broken_root = build_adf("Work", false, {});
    broken_root[880 * kBlock] ^= 0x01;
    CHECK(drive_takes(broken_root) == DriveDisk::NotDos);
    std::vector<u8> changed_boot_block = bootblock_image();
    changed_boot_block[100] ^= 0x55;
    CHECK(drive_takes(changed_boot_block) == DriveDisk::NotDos);
    CHECK(drive_takes(std::vector<u8>(kDisk, 0)) == DriveDisk::NotDos);
    std::vector<u8> long_names = build_adf("Work", false, {});
    long_names[3] = 7;
    CHECK(drive_takes(long_names) == DriveDisk::NotDos);
    CHECK(drive_takes(std::vector<u8>(1000, 0)) == DriveDisk::Rejected);
    CHECK(drive_disk({BootDiskKind::NotBootable, FsError::Io}) == DriveDisk::Rejected);
}

void df0_boots_at_priority_five() {
    CHECK(!hard_disk_boots_before_df0(false, 0));
    CHECK(!hard_disk_boots_before_df0(true, -100));
    CHECK(!hard_disk_boots_before_df0(true, 4));
    CHECK(!hard_disk_boots_before_df0(true, kDf0BootPriority));
    CHECK(hard_disk_boots_before_df0(true, kDf0BootPriority + 1));
    CHECK(hard_disk_boots_before_df0(true, 100));
}

// The theme comes from the volume dos boots from: a hard partition above
// priority 5 even with a volume in DF0:.
void the_theme_is_read_where_the_system_boots() {
    CHECK(theme_volume(true, false, false, 0) == ThemeVolume::Df0);
    CHECK(theme_volume(true, false, true, kDf0BootPriority) == ThemeVolume::Df0);
    CHECK(theme_volume(true, false, true, kDf0BootPriority + 1) == ThemeVolume::BootHard);
    CHECK(theme_volume(false, true, true, kDf0BootPriority + 1) == ThemeVolume::BootHard);
    CHECK(theme_volume(false, true, true, 0) == ThemeVolume::FirstWithFile);
    CHECK(theme_volume(false, false, true, -10) == ThemeVolume::BootHard);
    CHECK(theme_volume(false, false, false, 0) == ThemeVolume::FirstWithFile);
}

void reasons_describe_why_the_disk_does_not_start() {
    const char* const boot_block_reason = "a boot block disk with no file system";
    const BootDiskVerdict boot_block{BootDiskKind::BootBlock, FsError::BadBlock};
    CHECK(std::strcmp(boot_disk_reason(boot_block), boot_block_reason) == 0);
    const BootDiskVerdict not_dos{BootDiskKind::NotBootable, FsError::NotDos};
    CHECK(std::strcmp(boot_disk_reason(not_dos), "not a DOS disk") == 0);
}

}

int main() {
    a_formatted_image_is_a_volume();
    a_dos_boot_block_without_a_volume_is_a_boot_block_disk();
    a_changed_boot_block_is_not_bootable();
    a_loader_on_an_empty_volume_is_a_boot_block_disk();
    an_installed_disk_stays_a_volume();
    a_disk_with_a_startup_sequence_stays_a_volume();
    a_damaged_root_keeps_its_mount_error();
    kickstart_bytes_are_not_a_dos_disk();
    a_short_image_is_not_read_past_its_end();
    a_disk_without_a_volume_goes_in_the_drive();
    df0_boots_at_priority_five();
    reasons_describe_why_the_disk_does_not_start();
    the_theme_is_read_where_the_system_boots();
    return check::finish("test_boot_disk_kind");
}