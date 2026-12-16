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

#include "all_libs_rig.hpp"

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace exec_rig;

namespace {

constexpr u32 kNames = 0x9800;
constexpr u32 kGeometry = 0x9A00;
constexpr u32 kLabels = 0x9C00;
constexpr u32 kBuffer = 0x30000;
constexpr u32 kSectorSize = 512;
constexpr u32 kSectors = 1760;
constexpr u32 kBytes = kSectors * kSectorSize;

// The byte the floppy in DF0: holds at an offset.
u8 image_byte(u32 offset) {
    return static_cast<u8>((offset / kSectorSize) & 0xFF);
}

u32 create_request(Rig& r, u32& port, u32 size = IOSTD_SIZE) {
    CHECK_EQ(r.exec(exec_lvo::CreateMsgPort), ExitReason::Halt);
    port = r.cpu().d[0];
    CHECK(port != 0);
    r.cpu().a[0] = port;
    r.cpu().d[0] = size;
    CHECK_EQ(r.exec(exec_lvo::CreateIORequest), ExitReason::Halt);
    const u32 req = r.cpu().d[0];
    CHECK(req != 0);
    return req;
}

u32 open_device(Rig& r, u32 req, u32 unit) {
    r.cpu().a[0] = r.str(kNames, "trackdisk.device");
    r.cpu().d[0] = unit;
    r.cpu().a[1] = req;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::OpenDevice), ExitReason::Halt);
    return r.cpu().d[0];
}

void do_io(Rig& r, u32 req) {
    r.cpu().a[1] = req;
    CHECK_EQ(r.exec(exec_lvo::DoIO), ExitReason::Halt);
}

void close_request(Rig& r, u32 req, u32 port) {
    r.cpu().a[1] = req;
    CHECK_EQ(r.exec(exec_lvo::CloseDevice), ExitReason::Halt);
    r.cpu().a[0] = req;
    CHECK_EQ(r.exec(exec_lvo::DeleteIORequest), ExitReason::Halt);
    r.cpu().a[0] = port;
    CHECK_EQ(r.exec(exec_lvo::DeleteMsgPort), ExitReason::Halt);
}

void opens_units_and_fails_for_missing_ones() {
    Rig r;
    make_every_library(r);
    u32 port = 0;
    const u32 req = create_request(r, port);

    CHECK_EQ(open_device(r, req, 0), 0u);
    CHECK(r.get32(req + io_Unit) != 0);
    CHECK_EQ(r.get32(req + io_Device), g_trackdisk.device_base());
    r.cpu().a[1] = req;
    CHECK_EQ(r.exec(exec_lvo::CloseDevice), ExitReason::Halt);

    CHECK_EQ(open_device(r, req, 1), 0u);
    r.cpu().a[1] = req;
    CHECK_EQ(r.exec(exec_lvo::CloseDevice), ExitReason::Halt);

    CHECK_EQ(static_cast<i32>(open_device(r, req, 4)), static_cast<i32>(IOERR_OPENFAIL));
    CHECK_EQ(r.get8(req + io_Error), static_cast<u8>(IOERR_OPENFAIL));
    CHECK_EQ(r.get32(req + io_Unit), 0u);

    CHECK_EQ(open_device(r, req, 0), 0u);
    close_request(r, req, port);
}

void reads_sectors_by_byte_offset() {
    Rig r;
    make_every_library(r);
    u32 port = 0;
    const u32 req = create_request(r, port);
    CHECK_EQ(open_device(r, req, 0), 0u);

    r.put16(req + io_Command, CMD_READ);
    r.put32(req + io_Offset, 0x1600);
    r.put32(req + io_Length, 0x1600);
    r.put32(req + io_Data, kBuffer);
    do_io(r, req);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK_EQ(r.cpu().a[1], req);
    CHECK_EQ(r.get32(req + io_Actual), 0x1600u);
    for (u32 i = 0; i < 0x1600; ++i) {
        CHECK_EQ(r.get8(kBuffer + i), image_byte(0x1600 + i));
    }

    close_request(r, req, port);
}

void reads_to_the_end_of_the_image() {
    Rig r;
    make_every_library(r);
    u32 port = 0;
    const u32 req = create_request(r, port);
    CHECK_EQ(open_device(r, req, 0), 0u);

    r.put16(req + io_Command, CMD_READ);
    r.put32(req + io_Offset, 0xAC800);
    r.put32(req + io_Length, 0x1EE00);
    r.put32(req + io_Data, kBuffer);
    do_io(r, req);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK_EQ(r.get32(req + io_Actual), 0x1EE00u);
    CHECK_EQ(r.get8(kBuffer), image_byte(0xAC800));
    CHECK_EQ(r.get8(kBuffer + 0x1EE00 - 1), image_byte(0xAC800 + 0x1EE00 - 1));

    close_request(r, req, port);
}

void reports_byte_offset_errors() {
    Rig r;
    make_every_library(r);
    u32 port = 0;
    const u32 req = create_request(r, port);
    CHECK_EQ(open_device(r, req, 0), 0u);

    r.put16(req + io_Command, CMD_READ);
    r.put32(req + io_Length, kSectorSize);
    r.put32(req + io_Data, kBuffer);
    r.put32(req + io_Offset, 100);
    do_io(r, req);
    CHECK_EQ(static_cast<i32>(r.cpu().d[0]), static_cast<i32>(IOERR_BADLENGTH));

    r.put32(req + io_Offset, kBytes);
    do_io(r, req);
    CHECK_EQ(static_cast<i32>(r.cpu().d[0]), static_cast<i32>(IOERR_BADADDRESS));

    r.put32(req + io_Offset, 0);
    r.put32(req + io_Length, kBytes + kSectorSize);
    do_io(r, req);
    CHECK_EQ(static_cast<i32>(r.cpu().d[0]), static_cast<i32>(IOERR_BADADDRESS));

    close_request(r, req, port);
}

void writes_are_protected() {
    Rig r;
    make_every_library(r);
    u32 port = 0;
    const u32 req = create_request(r, port);
    CHECK_EQ(open_device(r, req, 0), 0u);

    const u16 commands[] = {CMD_WRITE, TD_FORMAT, TD_WRITE64};
    for (const u16 command : commands) {
        r.put16(req + io_Command, command);
        r.put32(req + io_Offset, 0);
        r.put32(req + io_Actual, 0);
        r.put32(req + io_Length, kSectorSize);
        r.put32(req + io_Data, kBuffer);
        do_io(r, req);
        CHECK_EQ(static_cast<i32>(r.cpu().d[0]), static_cast<i32>(TDERR_WriteProt));
    }

    close_request(r, req, port);
}

u32 transfer(Rig& r, u32 req, u16 command, u32 offset, u32 length) {
    r.put16(req + io_Command, command);
    r.put32(req + io_Offset, offset);
    r.put32(req + io_Actual, 0);
    r.put32(req + io_Length, length);
    r.put32(req + io_Data, kBuffer);
    do_io(r, req);
    return r.cpu().d[0];
}

u32 protect_status(Rig& r, u32 req) {
    r.put16(req + io_Command, TD_PROTSTATUS);
    do_io(r, req);
    return r.get32(req + io_Actual);
}

void writes_and_formats_a_writable_floppy() {
    Rig r;
    make_every_library(r);
    u32 port = 0;
    const u32 req = create_request(r, port);
    CHECK_EQ(open_device(r, req, 0), 0u);
    CHECK_EQ(protect_status(r, req), 1u);
    r.cpu().a[1] = req;
    CHECK_EQ(r.exec(exec_lvo::CloseDevice), ExitReason::Halt);
    CHECK_EQ(open_device(r, req, 2), 0u);
    CHECK_EQ(protect_status(r, req), 0u);

    for (u32 i = 0; i < 0x1600; ++i) {
        r.put8(kBuffer + i, 0xA5);
    }
    CHECK_EQ(transfer(r, req, CMD_WRITE, 0x1600, 0x1600), 0u);
    CHECK_EQ(r.get32(req + io_Actual), 0x1600u);
    CHECK_EQ(g_writable_floppy[0x1600], 0xA5u);
    CHECK_EQ(g_writable_floppy[2 * 0x1600 - 1], 0xA5u);
    CHECK_EQ(g_floppy_flushes, 1u);

    CHECK_EQ(transfer(r, req, TD_FORMAT, 0x1600, 0x1600), 0u);
    CHECK_EQ(static_cast<i32>(transfer(r, req, TD_FORMAT, 512, 0x1600)),
             static_cast<i32>(IOERR_BADLENGTH));
    CHECK_EQ(static_cast<i32>(transfer(r, req, TD_FORMAT, 0, 512)),
             static_cast<i32>(IOERR_BADLENGTH));

    const u32 flushes = g_floppy_flushes;
    CHECK_EQ(transfer(r, req, CMD_UPDATE, 0, 0), 0u);
    CHECK_EQ(g_floppy_flushes, flushes + 1);

    close_request(r, req, port);
}

void reports_floppy_properties() {
    Rig r;
    make_every_library(r);
    u32 port = 0;
    const u32 req = create_request(r, port);
    CHECK_EQ(open_device(r, req, 0), 0u);

    r.put16(req + io_Command, TD_CHANGESTATE);
    do_io(r, req);
    CHECK_EQ(r.get32(req + io_Actual), 0u);

    r.put16(req + io_Command, TD_PROTSTATUS);
    do_io(r, req);
    CHECK(r.get32(req + io_Actual) != 0);

    r.put16(req + io_Command, TD_GETNUMTRACKS);
    do_io(r, req);
    CHECK_EQ(r.get32(req + io_Actual), 160u);

    r.put16(req + io_Command, TD_GETDRIVETYPE);
    do_io(r, req);
    CHECK_EQ(r.get32(req + io_Actual), DRIVE3_5);

    r.put16(req + io_Command, TD_GETGEOMETRY);
    r.put32(req + io_Length, DG_SIZE);
    r.put32(req + io_Data, kGeometry);
    do_io(r, req);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK_EQ(r.get32(req + io_Actual), DG_SIZE);
    CHECK_EQ(r.get32(kGeometry + dg_SectorSize), kSectorSize);
    CHECK_EQ(r.get32(kGeometry + dg_TotalSectors), kSectors);
    CHECK_EQ(r.get32(kGeometry + dg_Cylinders), 80u);
    CHECK_EQ(r.get32(kGeometry + dg_CylSectors), 22u);
    CHECK_EQ(r.get32(kGeometry + dg_Heads), 2u);
    CHECK_EQ(r.get32(kGeometry + dg_TrackSectors), 11u);
    CHECK_EQ(r.get32(kGeometry + dg_BufMemType), MEMF_PUBLIC);
    CHECK_EQ(r.get8(kGeometry + dg_DeviceType), DG_DIRECT_ACCESS);
    CHECK_EQ(r.get8(kGeometry + dg_Flags), DGF_REMOVABLE);
    CHECK_EQ(r.get16(kGeometry + dg_Reserved), 0u);

    r.cpu().a[1] = req;
    CHECK_EQ(r.exec(exec_lvo::CloseDevice), ExitReason::Halt);
    CHECK_EQ(open_device(r, req, 1), 0u);
    r.put16(req + io_Command, TD_CHANGESTATE);
    do_io(r, req);
    CHECK_EQ(r.get32(req + io_Actual), 1u);

    close_request(r, req, port);
}

void reports_the_change_count() {
    Rig r;
    make_every_library(r);
    u32 port = 0;
    const u32 req = create_request(r, port);
    CHECK_EQ(open_device(r, req, 0), 0u);
    r.put16(req + io_Command, TD_CHANGENUM);
    do_io(r, req);
    CHECK_EQ(r.get32(req + io_Actual), 1u);
    CHECK_EQ(r.cpu().d[0], 0u);

    r.cpu().a[1] = req;
    CHECK_EQ(r.exec(exec_lvo::CloseDevice), ExitReason::Halt);
    CHECK_EQ(open_device(r, req, 1), 0u);
    r.put16(req + io_Command, TD_CHANGENUM);
    do_io(r, req);
    CHECK_EQ(r.get32(req + io_Actual), 0u);

    r.cpu().a[1] = req;
    CHECK_EQ(r.exec(exec_lvo::CloseDevice), ExitReason::Halt);
    g_floppy_units.unit[0].changes = 3;
    CHECK_EQ(open_device(r, req, 0), 0u);
    r.put16(req + io_Command, TD_CHANGENUM);
    do_io(r, req);
    CHECK_EQ(r.get32(req + io_Actual), 3u);

    g_floppy_units.unit[0].changes = 1;
    close_request(r, req, port);
}

void extended_commands_check_the_change_count() {
    Rig r;
    make_every_library(r);
    u32 port = 0;
    const u32 req = create_request(r, port, IOTD_SIZE);
    CHECK_EQ(open_device(r, req, 0), 0u);

    for (u32 i = 0; i < 0x600; ++i) {
        r.put8(kBuffer + i, 0xEE);
    }
    r.put16(req + io_Command, ETD_READ);
    r.put32(req + io_Offset, 0x1600);
    r.put32(req + io_Length, 0x600);
    r.put32(req + io_Data, kBuffer);
    r.put32(req + io_Actual, 0);
    r.put32(req + iotd_Count, 0);
    r.put32(req + iotd_SecLabel, 0);
    do_io(r, req);
    CHECK_EQ(static_cast<i32>(r.cpu().d[0]), static_cast<i32>(TDERR_DiskChanged));
    CHECK_EQ(r.get8(req + io_Error), static_cast<u8>(TDERR_DiskChanged));
    CHECK_EQ(r.get8(kBuffer), 0xEEu);

    r.put32(req + iotd_Count, 1);
    do_io(r, req);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK_EQ(r.get32(req + io_Actual), 0x600u);
    for (u32 i = 0; i < 0x600; ++i) {
        CHECK_EQ(r.get8(kBuffer + i), image_byte(0x1600 + i));
    }

    r.put32(req + iotd_Count, 5);
    r.put32(req + io_Actual, 0);
    do_io(r, req);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK_EQ(r.get32(req + io_Actual), 0x600u);

    const u16 extended_commands[] = {ETD_UPDATE, ETD_CLEAR, ETD_MOTOR, ETD_SEEK};
    for (const u16 command : extended_commands) {
        r.put16(req + io_Command, command);
        r.put32(req + iotd_Count, 1);
        do_io(r, req);
        CHECK_EQ(r.cpu().d[0], 0u);
        r.put32(req + iotd_Count, 0);
        do_io(r, req);
        CHECK_EQ(static_cast<i32>(r.cpu().d[0]), static_cast<i32>(TDERR_DiskChanged));
    }

    r.put16(req + io_Command, ETD_WRITE);
    r.put32(req + io_Offset, 0x1600);
    r.put32(req + io_Length, 0x200);
    r.put32(req + io_Data, kBuffer);
    r.put32(req + io_Actual, 0);
    r.put32(req + iotd_Count, 1);
    do_io(r, req);
    CHECK_EQ(static_cast<i32>(r.cpu().d[0]), static_cast<i32>(TDERR_WriteProt));

    close_request(r, req, port);
}

void extended_read_fills_sector_labels() {
    Rig r;
    make_every_library(r);
    u32 port = 0;
    const u32 req = create_request(r, port, IOTD_SIZE);
    CHECK_EQ(open_device(r, req, 0), 0u);

    for (u32 i = 0; i < 3 * TD_LABELSIZE + 4; ++i) {
        r.put8(kLabels + i, 0xFF);
    }
    r.put16(req + io_Command, ETD_READ);
    r.put32(req + io_Offset, 0x1600);
    r.put32(req + io_Length, 0x600);
    r.put32(req + io_Data, kBuffer);
    r.put32(req + io_Actual, 0);
    r.put32(req + iotd_Count, 1);
    r.put32(req + iotd_SecLabel, kLabels);
    do_io(r, req);
    CHECK_EQ(r.cpu().d[0], 0u);
    for (u32 i = 0; i < 3 * TD_LABELSIZE; ++i) {
        CHECK_EQ(r.get8(kLabels + i), 0u);
    }
    for (u32 i = 3 * TD_LABELSIZE; i < 3 * TD_LABELSIZE + 4; ++i) {
        CHECK_EQ(r.get8(kLabels + i), 0xFFu);
    }

    close_request(r, req, port);
}

void extended_write_changes_a_writable_floppy() {
    Rig r;
    make_every_library(r);
    u32 port = 0;
    const u32 req = create_request(r, port, IOTD_SIZE);
    CHECK_EQ(open_device(r, req, 2), 0u);

    for (u32 i = 0; i < 0x1600; ++i) {
        r.put8(kBuffer + i, 0x5A);
    }
    r.put16(req + io_Command, ETD_WRITE);
    r.put32(req + io_Offset, 0x1600);
    r.put32(req + io_Length, 0x1600);
    r.put32(req + io_Data, kBuffer);
    r.put32(req + io_Actual, 0);
    r.put32(req + iotd_Count, 0);
    r.put32(req + iotd_SecLabel, 0);
    do_io(r, req);
    CHECK_EQ(static_cast<i32>(r.cpu().d[0]), static_cast<i32>(TDERR_DiskChanged));
    CHECK(g_writable_floppy[0x1600] != 0x5A);

    r.put32(req + iotd_Count, 1);
    do_io(r, req);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK_EQ(g_writable_floppy[0x1600], 0x5Au);
    CHECK_EQ(g_writable_floppy[2 * 0x1600 - 1], 0x5Au);

    r.put16(req + io_Command, ETD_FORMAT);
    r.put32(req + io_Offset, 0x2C00);
    r.put32(req + io_Length, 0x1600);
    r.put32(req + io_Actual, 0);
    r.put32(req + iotd_Count, 1);
    do_io(r, req);
    CHECK_EQ(r.cpu().d[0], 0u);

    close_request(r, req, port);
}

void rejects_scsi_commands() {
    Rig r;
    make_every_library(r);
    u32 port = 0;
    const u32 req = create_request(r, port);
    CHECK_EQ(open_device(r, req, 0), 0u);

    r.put16(req + io_Command, HD_SCSICMD);
    do_io(r, req);
    CHECK_EQ(static_cast<i32>(r.cpu().d[0]), static_cast<i32>(IOERR_NOCMD));

    // TD_RAWREAD is 16, and its extended form is not answered.
    r.put16(req + io_Command, 0x8010);
    do_io(r, req);
    CHECK_EQ(static_cast<i32>(r.cpu().d[0]), static_cast<i32>(IOERR_NOCMD));

    close_request(r, req, port);
}

}

int main() {
    opens_units_and_fails_for_missing_ones();
    reads_sectors_by_byte_offset();
    reads_to_the_end_of_the_image();
    reports_byte_offset_errors();
    writes_are_protected();
    writes_and_formats_a_writable_floppy();
    reports_floppy_properties();
    reports_the_change_count();
    extended_commands_check_the_change_count();
    extended_read_fills_sector_labels();
    extended_write_changes_a_writable_floppy();
    rejects_scsi_commands();
    return check::finish("test_trackdisk_device");
}