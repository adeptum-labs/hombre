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
constexpr u32 kBuffer = 0x30000;

u32 create_request(Rig& r, u32& port) {
    CHECK_EQ(r.exec(exec_lvo::CreateMsgPort), ExitReason::Halt);
    port = r.cpu().d[0];
    CHECK(port != 0);
    r.cpu().a[0] = port;
    r.cpu().d[0] = IOSTD_SIZE;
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

void close_request(Rig& r, u32 req, u32 port) {
    r.cpu().a[1] = req;
    CHECK_EQ(r.exec(exec_lvo::CloseDevice), ExitReason::Halt);
    r.cpu().a[0] = req;
    CHECK_EQ(r.exec(exec_lvo::DeleteIORequest), ExitReason::Halt);
    r.cpu().a[0] = port;
    CHECK_EQ(r.exec(exec_lvo::DeleteMsgPort), ExitReason::Halt);
}

// A boot block's two moves: read the code through DoIO, then call it. The
// code returns a value in D0 and must leave A1 as the request.
void reads_a_boot_block_and_calls_its_code() {
    Rig r;
    make_every_library(r);
    u32 port = 0;
    const u32 req = create_request(r, port);
    CHECK_EQ(open_device(r, req, 0), 0u);

    r.put16(req + io_Command, CMD_READ);
    r.put32(req + io_Offset, 0);
    r.put32(req + io_Length, 1024);
    r.put32(req + io_Data, kBuffer);
    r.cpu().a[1] = req;
    CHECK_EQ(r.exec(exec_lvo::DoIO), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0u);
    CHECK_EQ(r.cpu().a[1], req);
    CHECK_EQ(r.get32(req + io_Actual), 1024u);
    CHECK_EQ(r.get8(kBuffer), 0u);
    CHECK_EQ(r.get8(kBuffer + 512), 1u);

    r.put16(kBuffer, 0x702A);      // moveq #42,d0
    r.put16(kBuffer + 2, 0x4E75);  // rts
    g_jit.flush();
    r.cpu().a[7] = kStack;
    r.cpu().sr = 0;
    r.cpu().exit = ExitReason::None;
    CHECK_EQ(g_jit.call_guest(kBuffer, 100000), ExitReason::Returned);
    CHECK_EQ(r.cpu().d[0], 42u);
    CHECK_EQ(r.cpu().a[1], req);

    close_request(r, req, port);
}

}

int main() {
    reads_a_boot_block_and_calls_its_code();
    return check::finish("test_boot_block");
}