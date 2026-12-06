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
constinit bool parameters_known = false;
// Set when the boot drive has no extended reads, as the disk an El Torito CD
// emulates has none; it is then read by cylinder, head and sector.
constinit bool boot_chs = false;
constinit u32 sectors_per_track = 0;
constinit u32 head_count = 0;
constinit bool progress = false;
constinit u32 sectors_since_dot = 0;
// Some BIOSes write more than the 26 bytes they were asked for. The buffer
// is larger than the 66 byte EDD block and is never on the stack.
alignas(2) constinit u8 parameter_buffer[0x42 + 32]{};
constinit u8 bounce_fill = 0xA5;

bool has_extended_access(u8 drive) {
    BiosRegs regs{};
    regs.eax = 0x4100;
    regs.ebx = 0x55AA;
    regs.edx = drive;
    bios_call(0x13, &regs);
    return (regs.eflags & kFlagCarry) == 0 && (regs.ebx & 0xFFFF) == 0xAA55 &&
           (regs.ecx & 1) != 0;
}

bool read_parameters(u8 drive, DriveParameters& out) {
    __builtin_memset(parameter_buffer, 0, sizeof parameter_buffer);
    *reinterpret_cast<u16*>(parameter_buffer) = sizeof(DriveParameters);
    BiosRegs regs{};
    regs.eax = 0x4800;
    regs.edx = drive;
    regs.ds = real_segment(parameter_buffer);
    regs.esi = real_offset(parameter_buffer);
    bios_call(0x13, &regs);
    if ((regs.eflags & kFlagCarry) != 0) {
        return false;
    }
    __builtin_memcpy(&out, parameter_buffer, sizeof out);
    return true;
}

// A read that reports success without moving data leaves this pattern,
// which cannot match what the installer wrote.
void poison_bounce(u32 count) {
    __builtin_memset(reinterpret_cast<void*>(BOUNCE_BUFFER), bounce_fill, count * 512);
    bounce_fill = static_cast<u8>(bounce_fill ^ 0xFF);
}

bool read_chunk(u8 drive, u64 lba, u32 count) {
    for (u32 attempt = 0; attempt < tries; ++attempt) {
        packet = DiskAddressPacket{sizeof(DiskAddressPacket), 0, static_cast<u16>(count), 0,
                                   static_cast<u16>(BOUNCE_BUFFER >> 4), lba};
        poison_bounce(count);
        BiosRegs regs{};
        regs.eax = 0x4200;
        regs.edx = drive;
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
        reset.edx = drive;
        bios_call(0x13, &reset);
    }
    return false;
}

bool read_geometry(u8 drive) {
    BiosRegs regs{};
    regs.eax = 0x0800;
    regs.edx = drive;
    bios_call(0x13, &regs);
    if ((regs.eflags & kFlagCarry) != 0 || (regs.ecx & 0x3F) == 0) {
        return false;
    }
    sectors_per_track = regs.ecx & 0x3F;
    head_count = ((regs.edx >> 8) & 0xFF) + 1;
    return true;
}

// count sectors within one track, into the bounce buffer.
bool read_track(u8 drive, u64 lba, u32 count) {
    const u32 track = static_cast<u32>(lba) / sectors_per_track;
    const u32 sector = static_cast<u32>(lba) % sectors_per_track + 1;
    const u32 cylinder = track / head_count;
    if (lba > 0xFFFFFFFFu || cylinder > 1023) {
        return false;
    }
    for (u32 attempt = 0; attempt < tries; ++attempt) {
        poison_bounce(count);
        BiosRegs regs{};
        regs.eax = 0x0200 | count;
        regs.ecx = (cylinder & 0xFF) << 8 | (cylinder >> 8) << 6 | sector;
        regs.edx = (track % head_count) << 8 | drive;
        regs.es = static_cast<u16>(BOUNCE_BUFFER >> 4);
        regs.ebx = 0;
        bios_call(0x13, &regs);
        if ((regs.eflags & kFlagCarry) == 0) {
            return true;
        }
        BiosRegs reset{};
        reset.edx = drive;
        bios_call(0x13, &reset);
    }
    bios_log::detail_begin();
    bios_log::write("disk read failed at sector ");
    bios_log::write_dec(lba);
    bios_log::detail_end();
    return false;
}

bool write_chunk(u8 drive, u64 lba, u32 count) {
    for (u32 attempt = 0; attempt < tries; ++attempt) {
        packet = DiskAddressPacket{sizeof(DiskAddressPacket), 0, static_cast<u16>(count), 0,
                                   static_cast<u16>(BOUNCE_BUFFER >> 4), lba};
        BiosRegs regs{};
        regs.eax = 0x4300;
        regs.edx = drive;
        regs.ds = real_segment(&packet);
        regs.esi = real_offset(&packet);
        bios_call(0x13, &regs);
        if ((regs.eflags & kFlagCarry) == 0) {
            return true;
        }
        bios_log::detail_begin();
        bios_log::write("disk write failed at sector ");
        bios_log::write_dec(lba);
        bios_log::write(", status ");
        bios_log::write_hex((regs.eax >> 8) & 0xFF);
        bios_log::detail_end();
        BiosRegs reset{};
        reset.edx = drive;
        bios_call(0x13, &reset);
    }
    return false;
}

bool transfer(bool write, u8 drive, u64 lba, u32 count, void* buffer, bool show) {
    u8* data = static_cast<u8*>(buffer);
    while (count > 0) {
        const bool chs = boot_chs && drive == boot_drive;
        u32 n = count < chunk_sectors ? count : chunk_sectors;
        if (chs) {
            const u32 left =
                sectors_per_track - static_cast<u32>(lba) % sectors_per_track;
            n = n < left ? n : left;
        }
        if (write) {
            __builtin_memcpy(reinterpret_cast<void*>(BOUNCE_BUFFER), data, n * 512);
            if (!write_chunk(drive, lba, n)) {
                return false;
            }
        } else {
            if (!(chs ? read_track(drive, lba, n) : read_chunk(drive, lba, n))) {
                return false;
            }
            __builtin_memcpy(data, reinterpret_cast<const void*>(BOUNCE_BUFFER), n * 512);
        }
        data += n * 512;
        lba += n;
        count -= n;
        if (show) {
            sectors_since_dot += n;
            if (sectors_since_dot >= 2048) {
                sectors_since_dot -= 2048;
                bios_log::write(".");
            }
        }
    }
    return true;
}

}

void disk_init(u8 drive) {
    boot_drive = drive;
    if (!has_extended_access(drive)) {
        if (!read_geometry(drive)) {
            bios_log::fatal("the BIOS offers no way to read the boot drive");
        }
        boot_chs = true;
        parameters_known = true;
        bios_log::write("bios: disk ");
        bios_log::write_hex(drive);
        bios_log::write(": read by cylinder, head and sector\n");
        return;
    }

    parameters_known = read_parameters(drive, parameters);
    u32 sector_bytes = 512;
    if (parameters_known && parameters.sector_bytes != 0) {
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
    return transfer(false, boot_drive, lba, count, dest, progress);
}

void disk_show_progress(bool on) {
    progress = on;
    sectors_since_dot = 0;
}

bool disk_boot_parameters_known() {
    return parameters_known;
}

u64 disk_boot_sectors() {
    return parameters_known && !boot_chs ? parameters.sectors : 0;
}

// The BIOS data area counts the hard disks, but a BIOS that boots a CD in
// hard disk emulation may leave the emulated disk out of the count while it
// takes 0x80, so the last real disk lies one number past the count. One more
// drive than counted is asked for, at most the eight drive numbers looked at
// before; one that does not exist fails the extensions check at once.
u32 disk_other_drives(DiskDrive* drives, u32 max) {
    constexpr usize bda_hard_disks = 0x475;
    constexpr u32 max_drives = 8;
    u32 count = *reinterpret_cast<volatile u8*>(bda_hard_disks);
    if (count == 0 || count >= max_drives) {
        count = max_drives;
    } else {
        ++count;
    }
    u32 filled = 0;
    for (u32 n = 0; n < count; ++n) {
        const u8 drive = static_cast<u8>(0x80 + n);
        if (drive == boot_drive || !has_extended_access(drive)) {
            continue;
        }
        DriveParameters found{};
        if (!read_parameters(drive, found) || found.sectors == 0 ||
            found.sectors == ~0ull ||
            (found.sector_bytes != 0 && found.sector_bytes != 512)) {
            continue;
        }
        if (filled < max) {
            drives[filled++] =
                DiskDrive{drive, found.sectors, (found.flags & 0x04) != 0};
        }
    }
    return filled;
}

bool disk_drive_read(u8 drive, u64 lba, u32 count, void* dest) {
    return transfer(false, drive, lba, count, dest, false);
}

bool disk_drive_write(u8 drive, u64 lba, u32 count, const void* src) {
    return transfer(true, drive, lba, count, const_cast<void*>(src), false);
}

}
