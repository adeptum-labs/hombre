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
#include "../common/port_io.hpp"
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
    bool removable;
    InstallPartitionTable table;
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
// follows the clock. A BIOS without the wait gets a bounded spin.
void wait_10ms() {
    BiosRegs regs{};
    regs.eax = 0x8600;
    regs.edx = 10000;
    bios_call(0x15, &regs);
    if ((regs.eflags & kFlagCarry) == 0) {
        return;
    }
    for (u32 i = 0; i < 100000; ++i) {
        inb(0x80);
    }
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

void drain_keys() {
    while (key_ready()) {
        key_read();
    }
}

void echo(char c) {
    const char text[2] = {c, '\0'};
    bios_log::tty_write(text);
}

void erase_last() {
    bios_log::tty_write("\b \b");
}

void progress(void*, u64 done, u64) {
    if (done % 2048 == 0) {
        bios_log::write(".");
    }
}

bool choose_target(const Target* targets, u32 count, u32& index) {
    drain_keys();
    for (u32 i = 0; i < count; ++i) {
        bios_log::write_dec(i + 1);
        bios_log::write(": ");
        bios_log::write_dec(targets[i].sectors / 2048);
        bios_log::write(" MiB, ");
        bios_log::write(partition_table_text(targets[i].table));
        bios_log::write(", BIOS drive ");
        bios_log::write_hex(targets[i].drive);
        if (targets[i].removable) {
            bios_log::write(", removable");
        }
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
    drain_keys();
    bios_log::write("Everything on disk ");
    bios_log::write_dec(number);
    bios_log::write(" (");
    bios_log::write_dec(mib);
    bios_log::write(" MiB) will be erased.\n");
    bios_log::write("Type YES and press Enter: ");
    YesLine line;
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
            if (line.backspace()) {
                erase_last();
            }
            continue;
        }
        if (ascii >= 0x20 && ascii < 0x7F) {
            line.push(static_cast<char>(ascii));
            echo(static_cast<char>(ascii));
        }
    }
    bios_log::write("\n");
    return line.is_yes();
}

}

void install_offer(u8* buffer) {
    if (buffer == nullptr || !disk_boot_parameters_known()) {
        return;
    }
    const InstallSource source{&source_read, nullptr, disk_boot_sectors()};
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
                                  drives[i].removable, partition_table_kind(buffer)};
    }
    if (count == 0) {
        return;
    }

    bios_log::write("Press I within 3 seconds to install Hombre to a hard disk");
    u32 start = ticks();
    u32 last = start;
    bool answer = false;
    for (;;) {
        const u32 now = ticks();
        if (now < last) {
            start = now;
            last = now;
            continue;
        }
        if (static_cast<u32>(now - start) >= prompt_ticks) {
            break;
        }
        if (key_ready()) {
            const u8 ascii = ascii_of(key_read());
            if (ascii == 'i' || ascii == 'I') {
                answer = true;
                break;
            }
        }
        if (now == last) {
            wait_10ms();
        } else {
            last = now;
        }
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
    bios_log::write(result.target_touched ? ". The disk will not boot.\n"
                                         : ". The disk was not changed.\n");
}

}
