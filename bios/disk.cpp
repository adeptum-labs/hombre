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


#include "disk.hpp"

#include "bios_call.hpp"
#include "layout.h"
#include "log.hpp"

namespace hombre {

namespace {

constexpr u32 chunk_sectors = 64;
constexpr u32 tries = 3;

struct [[gnu::packed]] DiskAddressPacket {
    u8 size;
    u8 reserved;
    u16 count;
    u16 offset;
    u16 segment;
    u64 lba;
};

struct [[gnu::packed]] DriveParameters {
    u16 size;
    u16 flags;
    u32 cylinders;
    u32 heads;
    u32 sectors_per_track;
    u64 sectors;
    u16 sector_bytes;
};

constinit u8 boot_drive = 0x80;
constinit DiskAddressPacket packet{};
constinit DriveParameters parameters{};
constinit bool progress = false;
constinit u32 sectors_since_dot = 0;

bool read_chunk(u64 lba, u32 count) {
    for (u32 attempt = 0; attempt < tries; ++attempt) {
        packet = DiskAddressPacket{sizeof(DiskAddressPacket), 0, static_cast<u16>(count), 0,
                                   static_cast<u16>(BOUNCE_BUFFER >> 4), lba};
        BiosRegs regs{};
        regs.eax = 0x4200;
        regs.edx = boot_drive;
        regs.ds = real_segment(&packet);
        regs.esi = real_offset(&packet);
        bios_call(0x13, &regs);
        if ((regs.eflags & kFlagCarry) == 0) {
            return true;
        }
        bios_log::detail_begin();
        bios_log::write("disk read failed at sector ");
        bios_log::write_dec(lba);
        bios_log::write(", status ");
        bios_log::write_hex((regs.eax >> 8) & 0xFF);
        bios_log::detail_end();
        BiosRegs reset{};
        reset.edx = boot_drive;
        bios_call(0x13, &reset);
    }
    return false;
}

}

void disk_init(u8 drive) {
    boot_drive = drive;
    BiosRegs regs{};
    regs.eax = 0x4100;
    regs.ebx = 0x55AA;
    regs.edx = drive;
    bios_call(0x13, &regs);
    if ((regs.eflags & kFlagCarry) != 0 || (regs.ebx & 0xFFFF) != 0xAA55 ||
        (regs.ecx & 1) == 0) {
        bios_log::fatal("the BIOS has no INT 13h extended reads for the boot drive");
    }

    parameters = DriveParameters{};
    parameters.size = sizeof(DriveParameters);
    regs = BiosRegs{};
    regs.eax = 0x4800;
    regs.edx = drive;
    regs.ds = real_segment(&parameters);
    regs.esi = real_offset(&parameters);
    bios_call(0x13, &regs);
    u32 sector_bytes = 512;
    if ((regs.eflags & kFlagCarry) == 0 && parameters.sector_bytes != 0) {
        sector_bytes = parameters.sector_bytes;
    }
    bios_log::write("bios: disk ");
    bios_log::write_hex(drive);
    bios_log::write(": ");
    bios_log::write_dec(parameters.sectors);
    bios_log::write(" sectors of ");
    bios_log::write_dec(sector_bytes);
    bios_log::write(" bytes\n");
    if (sector_bytes != 512) {
        bios_log::fatal("the boot disk's sectors are not 512 bytes");
    }
}

bool disk_read(void*, u64 lba, u32 count, void* dest) {
    u8* to = static_cast<u8*>(dest);
    while (count > 0) {
        const u32 n = count < chunk_sectors ? count : chunk_sectors;
        if (!read_chunk(lba, n)) {
            return false;
        }
        __builtin_memcpy(to, reinterpret_cast<const void*>(BOUNCE_BUFFER), n * 512);
        to += n * 512;
        lba += n;
        count -= n;
        if (progress) {
            sectors_since_dot += n;
            if (sectors_since_dot >= 2048) {
                sectors_since_dot -= 2048;
                bios_log::write(".");
            }
        }
    }
    return true;
}

void disk_show_progress(bool on) {
    progress = on;
    sectors_since_dot = 0;
}

}
