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

#include "exec.hpp"

// What the native devices share. It lies with exec, whose names it needs:
// the headers directly in libs/ are below exec and cannot include it.

namespace hombre::native {

// Ends the run with BusError when a native is given a null guest pointer.
inline void fault_null(Bus& b) {
    b.bytes_at(0, b.machine().mem.size + 1);
}

// A successful Open of the device at dev.
inline void count_open(Bus& b, u32 dev) {
    b.w16(dev + ndk::LIB_OPENCNT, b.r16(dev + ndk::LIB_OPENCNT) + 1);
    b.w8(dev + ndk::LIB_FLAGS, b.r8(dev + ndk::LIB_FLAGS) & ~ndk::LIBF_DELEXP);
}

// A Close of it; the count stops at 0.
inline void count_close(Bus& b, u32 dev) {
    const u32 count = b.r16(dev + ndk::LIB_OPENCNT);
    if (count != 0) {
        b.w16(dev + ndk::LIB_OPENCNT, count - 1);
    }
}

// Ends an Open that has no unit to give.
inline void fail_open(Bus& b, u32 io_raw) {
    b.w32(io_raw + ndk::io_Unit, 0);
    b.w32(io_raw + ndk::io_Device, 0);
    b.w8(io_raw + ndk::io_Error, static_cast<u8>(ndk::IOERR_OPENFAIL));
    if (b.ok()) {
        set_result(b.machine(), static_cast<u32>(-1));
    }
}

// Ends a request in BeginIO, replying to it unless it was issued with
// IOF_QUICK.
inline void complete_now(Exec& exec, Bus& b, u32 io_raw, u8 flags, i8 err) {
    b.w8(io_raw + ndk::io_Error, static_cast<u8>(err));
    if (b.ok() && (flags & ndk::IOF_QUICK) == 0) {
        exec.reply_message(io_raw);
    }
}

}
