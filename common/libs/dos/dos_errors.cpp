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

#include "dos_internal.hpp"

namespace hombre {

using namespace dos_detail;

// --- errors ------------------------------------------------------------

void DosOps::io_err(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 code = b.r32(d.cur().process + pr_Result2);
    native::set_result(m, code);
}

void DosOps::set_io_err_lvo(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 old = b.r32(d.cur().process + pr_Result2);
    set_io_err(d, b, m.cpu.d[1]);
    native::set_result(m, old);
}

// "header: message", or the message alone, cut to capacity - 1
// characters, into text. Returns its length; false in ok if the header
// faulted.
u32 DosOps::fault_text(Bus& b, u32 code, u32 header, char (&text)[kFaultText]) {
    u32 n = 0;
    auto add = [&](char c) {
        if (n + 1 < kFaultText) {
            text[n++] = c;
        }
    };
    if (header != 0) {
        for (u32 i = 0; n + 1 < kFaultText; ++i) {
            const u32 c = b.r8(header + i);
            if (!b.ok() || c == 0) {
                break;
            }
            add(static_cast<char>(c));
        }
        add(':');
        add(' ');
    }
    n += copy_fault_message(code, text + n, kFaultText - n);
    text[n] = '\0';
    return n;
}

// Fault(code, header, buffer, length) puts at most length - 1
// characters and a NUL into the buffer and returns their count; code 0
// gives an empty string.
void DosOps::fault(void*, Machine& m) {
    Bus b(m);
    const u32 code = m.cpu.d[1];
    const u32 header = m.cpu.d[2];
    const u32 buffer = m.cpu.d[3];
    const u32 length = m.cpu.d[4];
    if (length == 0 || (length & 0x80000000) != 0) {
        native::set_result(m, 0);
        return;
    }
    char text[kFaultText];
    u32 n = 0;
    if (code != 0) {
        n = fault_text(b, code, header, text);
    }
    if (!b.ok()) {
        return;
    }
    n = n < length - 1 ? n : length - 1;
    for (u32 i = 0; i < n; ++i) {
        b.w8(buffer + i, static_cast<u8>(text[i]));
    }
    b.w8(buffer + n, 0);
    native::set_result(m, n);
}

// PrintFault prints to Output() and sets IoErr to the code; code 0
// prints nothing.
void DosOps::print_fault(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 code = m.cpu.d[1];
    bool ok = true;
    if (code != 0) {
        char text[kFaultText];
        fault_text(b, code, m.cpu.d[2], text);
        const u32 fh = b.r32(d.cur().process + pr_COS);
        if (!b.ok()) {
            return;
        }
        const i64 slot = output_slot(d, b, fh, "PrintFault to");
        if (slot < 0) {
            ok = false;
        } else {
            Sink out(d, b, static_cast<u32>(slot));
            ok = out.text(text) && out.put('\n') && out.flush();
        }
    }
    set_io_err(d, b, code);
    native::set_result(m, ok ? DOSTRUE : DOSFALSE);
}

void DosOps::error_report(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 code = m.cpu.d[1];
    if (code != 0) {
        char text[kFaultText];
        fault_text(b, code, 0, text);
        const u32 fh = b.r32(d.cur().process + pr_COS);
        if (!b.ok()) {
            return;
        }
        const i64 slot = handle_slot(d, fh);
        const u32 out_slot = slot >= 0 && (d.files_[slot].stream == Dos::Stream::Console ||
                                           d.files_[slot].stream == Dos::Stream::Con)
                                 ? static_cast<u32>(slot)
                                 : kConsoleOut;
        Sink out(d, b, out_slot);
        out.text(text);
        out.put('\n');
        out.flush();
    }
    if (b.ok()) {
        native::set_result(m, DOSTRUE);
    }
}

}
