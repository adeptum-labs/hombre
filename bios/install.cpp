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

#include "install.hpp"

#include "../common/install_plan.hpp"
#include "bios_call.hpp"
#include "disk.hpp"
#include "log.hpp"

namespace hombre {

namespace {

constexpr u32 max_targets = 8;
constexpr u32 prompt_ticks = 55; // 3 seconds at 18.2 ticks a second
constexpr usize tick_count = 0x46C;
constexpr u32 flag_zero = 0x40;

struct Target {
    u8 drive;
    u64 sectors;
    bool has_table;
};

struct DriveContext {
    u8 drive;
};

bool source_read(void*, u64 lba, u32 count, u8* out) {
    return disk_read(nullptr, lba, count, out);
}

bool target_read(void* ctx, u64 lba, u32 count, u8* out) {
    return disk_drive_read(static_cast<DriveContext*>(ctx)->drive, lba, count, out);
}

bool target_write(void* ctx, u64 lba, u32 count, const u8* in) {
    return disk_drive_write(static_cast<DriveContext*>(ctx)->drive, lba, count, in);
}

u32 ticks() {
    return *reinterpret_cast<volatile u32*>(tick_count);
}

// Lets the BIOS timer run while the key is awaited, so the tick count
// follows the clock. False when this BIOS has no such wait.
bool wait_50ms() {
    BiosRegs regs{};
    regs.eax = 0x8600;
    regs.edx = 50000;
    bios_call(0x15, &regs);
    return (regs.eflags & kFlagCarry) == 0;
}

bool key_ready() {
    BiosRegs regs{};
    regs.eax = 0x0100;
    bios_call(0x16, &regs);
    return (regs.eflags & flag_zero) == 0;
}

u16 key_read() {
    BiosRegs regs{};
    bios_call(0x16, &regs);
    return static_cast<u16>(regs.eax);
}

u8 ascii_of(u16 key) {
    return static_cast<u8>(key & 0xFF);
}

u8 scan_of(u16 key) {
    return static_cast<u8>(key >> 8);
}

bool escape_key(u16 key) {
    return ascii_of(key) == 0x1B || scan_of(key) == 0x01;
}

void echo(char c) {
    const char text[2] = {c, '\0'};
    bios_log::write(text);
}

void progress(void*, u64 done, u64) {
    if (done % 2048 == 0) {
        bios_log::write(".");
    }
}

bool choose_target(const Target* targets, u32 count, u32& index) {
    for (u32 i = 0; i < count; ++i) {
        bios_log::write_dec(i + 1);
        bios_log::write(": ");
        bios_log::write_dec(targets[i].sectors / 2048);
        bios_log::write(" MiB, ");
        bios_log::write(targets[i].has_table ? "partition table" : "no partition table");
        bios_log::write("\n");
    }
    bios_log::write("Choose a disk from 1 to ");
    bios_log::write_dec(count);
    bios_log::write(", Esc to cancel: ");
    const u16 key = key_read();
    const u8 ascii = ascii_of(key);
    const bool valid = !escape_key(key) && ascii >= '1' &&
                       ascii < static_cast<u8>('1' + count);
    bios_log::write("\n");
    if (!valid) {
        return false;
    }
    index = static_cast<u32>(ascii - '1');
    return true;
}

bool confirm_erase(u32 number, u64 mib) {
    bios_log::write("Everything on disk ");
    bios_log::write_dec(number);
    bios_log::write(" (");
    bios_log::write_dec(mib);
    bios_log::write(" MiB) will be erased.\n");
    bios_log::write("Type YES and press Enter: ");
    char text[8]{};
    u32 length = 0;
    bool too_long = false;
    for (;;) {
        const u16 key = key_read();
        if (escape_key(key)) {
            bios_log::write("\n");
            return false;
        }
        const u8 ascii = ascii_of(key);
        if (ascii == 0x0D) {
            break;
        }
        if (ascii == 0x08) {
            if (length > 0) {
                --length;
            }
            continue;
        }
        if (ascii >= 0x20 && ascii < 0x7F) {
            if (length < sizeof text) {
                text[length++] = static_cast<char>(ascii);
            } else {
                too_long = true;
            }
            echo(static_cast<char>(ascii));
        }
    }
    bios_log::write("\n");
    return !too_long && length == 3 && text[0] == 'Y' && text[1] == 'E' && text[2] == 'S';
}

}

void install_offer(u8* buffer) {
    if (buffer == nullptr || !disk_boot_parameters_known()) {
        return;
    }
    const InstallSource source{&source_read, nullptr};
    const InstallOutcome analysis = analyze_install_source(source, buffer);
    if (!analysis.ok()) {
        return;
    }
    const u64 required = install_required_sectors(analysis);

    DiskDrive drives[8];
    const u32 drive_count = disk_other_drives(drives, 8);
    Target targets[max_targets]{};
    u32 count = 0;
    for (u32 i = 0; i < drive_count && count < max_targets; ++i) {
        if (drives[i].sectors < required ||
            !disk_drive_read(drives[i].number, 0, 1, buffer)) {
            continue;
        }
        targets[count++] = Target{drives[i].number, drives[i].sectors,
                                  buffer[510] == 0x55 && buffer[511] == 0xAA};
    }
    if (count == 0) {
        return;
    }

    bios_log::write("Press I within 3 seconds to install Hombre to a hard disk");
    const u32 start = ticks();
    u32 waited_ms = 0;
    bool answer = false;
    while (static_cast<u32>(ticks() - start) < prompt_ticks && waited_ms < 3000) {
        if (key_ready()) {
            const u8 ascii = ascii_of(key_read());
            if (ascii == 'i' || ascii == 'I') {
                answer = true;
                break;
            }
        }
        waited_ms += wait_50ms() ? 50 : 1;
    }
    bios_log::write("\n");
    if (!answer) {
        return;
    }

    u32 index = 0;
    if (!choose_target(targets, count, index)) {
        bios_log::write("Installation cancelled.\n");
        return;
    }
    const Target& target = targets[index];
    if (!confirm_erase(index + 1, target.sectors / 2048)) {
        bios_log::write("Installation cancelled.\n");
        return;
    }

    DriveContext context{target.drive};
    const InstallTarget io{&target_read, &target_write, &context};
    const InstallOutcome result =
        install_boot_medium(source, io, target.sectors, buffer, &progress, nullptr);
    bios_log::write("\n");
    if (result.ok()) {
        bios_log::write("Installed. Remove the boot medium before the next start.\n");
        return;
    }
    bios_log::write("Installation failed: ");
    bios_log::write(install_result_text(result.result));
    if (result.result == InstallResult::SourceReadError ||
        result.result == InstallResult::TargetReadError ||
        result.result == InstallResult::TargetWriteError ||
        result.result == InstallResult::VerifyError) {
        bios_log::write(" at sector ");
        bios_log::write_dec(result.failed_sector);
    }
    bios_log::write(". The disk will not boot.\n");
}

}
