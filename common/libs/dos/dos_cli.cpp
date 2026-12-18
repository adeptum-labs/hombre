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

// StrToLong(string, value): the decimal number at the start of string,
// after spaces and tabs and an optional sign, into the long at value.
// D0 is the number of characters it took, the blanks included, or -1,
// with 0 stored, if no digit follows them. The value wraps modulo 2^32.
void DosOps::str_to_long(void*, Machine& m) {
    Bus b(m);
    const u32 s = m.cpu.d[1];
    const u32 out = m.cpu.d[2];
    u32 at = 0;
    u32 c = b.r8(s);
    while ((c == ' ' || c == '\t') && b.ok()) {
        c = b.r8(s + ++at);
    }
    const bool negative = c == '-';
    if (c == '-' || c == '+') {
        c = b.r8(s + ++at);
    }
    u32 value = 0;
    u32 digits = 0;
    while (c >= '0' && c <= '9' && b.ok()) {
        value = value * 10 + (c - '0');
        ++digits;
        c = b.r8(s + ++at);
    }
    if (!b.ok()) {
        return;
    }
    b.w32(out, digits == 0 ? 0 : negative ? 0u - value : value);
    if (b.ok()) {
        native::set_result(m, digits == 0 ? 0xFFFFFFFF : at);
    }
}

void DosOps::cli(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 bptr = b.r32(d.cur().process + pr_CLI);
    native::set_result(m, bptr << 2);
}

void DosOps::get_file_sys_task(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 port = b.r32(d.cur().process + pr_FileSystemTask);
    if (b.ok()) {
        native::set_result(m, port);
    }
}

void DosOps::set_file_sys_task(void* ctx, Machine& m) {
    select(m, of(ctx), pr_FileSystemTask);
}

// GetConsoleTask: the process's console handler port, which Open("*")
// opens.
void DosOps::get_console_task(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 port = b.r32(d.cur().process + pr_ConsoleTask);
    if (b.ok()) {
        native::set_result(m, port);
    }
}

// SetConsoleTask(port D1): the old console port comes back.
void DosOps::set_console_task(void* ctx, Machine& m) {
    select(m, of(ctx), pr_ConsoleTask);
}

void DosOps::max_cli(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    u32 highest = 0;
    for (u32 i = 0; i < d.procs_.size(); ++i) {
        const Dos::ProcContext& p = d.procs_[i];
        if (p.used && p.cli_number > highest) {
            highest = p.cli_number;
        }
    }
    native::set_result(m, highest);
}

void DosOps::find_cli_proc(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    const u32 number = m.cpu.d[1];
    for (u32 i = 0; i < d.procs_.size(); ++i) {
        const Dos::ProcContext& p = d.procs_[i];
        if (p.used && p.cli_number == number && number != 0) {
            native::set_result(m, p.process);
            return;
        }
    }
    native::set_result(m, 0);
}

void DosOps::find_segment(void*, Machine& m) { native::set_result(m, 0); }

void DosOps::get_arg_str(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 arg = b.r32(d.cur().process + pr_Arguments);
    if (b.ok()) {
        native::set_result(m, arg);
    }
}

void DosOps::set_arg_str(void* ctx, Machine& m) { select(m, of(ctx), pr_Arguments); }

// Reads a CLI BSTR field of the process into a host buffer. False if
// out/size invalid, no CLI exists, or the string does not fit.
bool DosOps::read_cli_bstr_host(Bus& b, u32 process, u32 field, char* out, u32 size) {
    if (out == nullptr || size == 0) {
        return false;
    }
    out[0] = '\0';
    const u32 cli_bptr = b.r32(process + pr_CLI);
    if (!b.ok() || cli_bptr == 0) {
        return false;
    }
    const u32 bstr_bptr = b.r32((cli_bptr << 2) + field);
    if (!b.ok()) {
        return false;
    }
    if (bstr_bptr == 0) {
        return true;
    }
    const u32 bstr = bstr_bptr << 2;
    const u32 slen = b.r8(bstr);
    if (!b.ok()) {
        return false;
    }
    const u32 copy = slen < size - 1 ? slen : size - 1;
    for (u32 i = 0; i < copy; ++i) {
        out[i] = static_cast<char>(b.r8(bstr + 1 + i));
    }
    out[copy] = '\0';
    return b.ok() && slen + 1 <= size;
}

// Copies the BSTR at bptr into out, without its length byte.
void DosOps::read_bstr_guest(Bus& b, u32 bptr, char* out, u32 size) {
    if (size == 0) {
        return;
    }
    out[0] = '\0';
    if (bptr == 0) {
        return;
    }
    const u32 at = bptr << 2;
    const u32 len = b.r8(at);
    const u32 copy = len < size - 1 ? len : size - 1;
    for (u32 i = 0; i < copy; ++i) {
        out[i] = static_cast<char>(b.r8(at + 1 + i));
    }
    out[copy] = '\0';
}

// Copies the string into the buffer the process's CLI keeps for the
// field. A CLI need not be one dos made for the process: a Workbench
// tool may make its own with AllocDosObject.
void DosOps::set_cli_bstr(Dos& d, Bus& b, u32 field, u32 str_addr) {
    if (str_addr == 0) {
        fail(d, b, ERROR_REQUIRED_ARG_MISSING, DOSFALSE);
        return;
    }
    char buf[kMaxName];
    if (!b.string(str_addr, buf, kMaxName)) {
        if (b.ok()) {
            fail(d, b, ERROR_LINE_TOO_LONG, DOSFALSE);
        }
        return;
    }
    const u32 cli_bptr = b.r32(d.cur().process + pr_CLI);
    if (!b.ok()) {
        return;
    }
    if (cli_bptr == 0) {
        fail(d, b, ERROR_OBJECT_NOT_FOUND, DOSFALSE);
        return;
    }
    const u32 dest = b.r32((cli_bptr << 2) + field) << 2;
    if (!b.ok()) {
        return;
    }
    if (dest == 0) {
        fail(d, b, ERROR_OBJECT_NOT_FOUND, DOSFALSE);
        return;
    }
    put_bstr(b, dest, buf, 255);
    if (b.ok()) {
        native::set_result(b.machine(), DOSTRUE);
    }
}

void DosOps::get_cli_bstr(Dos& d, Bus& b, u32 field, u32 buf_addr, u32 len) {
    if (buf_addr == 0 || len == 0 || (len & 0x80000000) != 0) {
        fail(d, b, ERROR_LINE_TOO_LONG, DOSFALSE);
        return;
    }
    const u32 cli_bptr = b.r32(d.cur().process + pr_CLI);
    if (!b.ok()) {
        return;
    }
    if (cli_bptr == 0) {
        fail(d, b, ERROR_OBJECT_NOT_FOUND, DOSFALSE);
        return;
    }
    const u32 bstr_bptr = b.r32((cli_bptr << 2) + field);
    if (!b.ok()) {
        return;
    }
    if (bstr_bptr == 0) {
        b.w8(buf_addr, 0);
        if (b.ok()) {
            native::set_result(b.machine(), DOSTRUE);
        }
        return;
    }
    const u32 bstr = bstr_bptr << 2;
    const u32 slen = b.r8(bstr);
    if (!b.ok()) {
        return;
    }
    if (slen + 1 > len) {
        fail(d, b, ERROR_LINE_TOO_LONG, DOSFALSE);
        return;
    }
    for (u32 i = 0; i < slen; ++i) {
        b.w8(buf_addr + i, b.r8(bstr + 1 + i));
    }
    b.w8(buf_addr + slen, 0);
    if (b.ok()) {
        native::set_result(b.machine(), DOSTRUE);
    }
}

void DosOps::set_current_dir_name(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    set_cli_bstr(d, b, cli_SetName, m.cpu.d[1]);
}

void DosOps::get_current_dir_name(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    get_cli_bstr(d, b, cli_SetName, m.cpu.d[1], m.cpu.d[2]);
}

void DosOps::set_program_name(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    set_cli_bstr(d, b, cli_CommandName, m.cpu.d[1]);
}

// A lock on the directory of the program at path, which the caller
// frees: the path up to its last '/' or ':', or the current directory
// for a bare name. A '/' at the start or after another one names a
// parent and stays, so "/prog" is in the parent of the current
// directory. 0 if it cannot be had.
u32 DosOps::program_dir_lock(Dos& d, Bus& b, const char* path, u32 process) {
    char dir[Dos::kMaxPath];
    u32 cut = 0;
    u32 length = 0;
    for (; path[length] != '\0' && length + 1 < Dos::kMaxPath; ++length) {
        dir[length] = path[length];
        if (path[length] == ':') {
            cut = length + 1;
        } else if (path[length] == '/') {
            cut = length == 0 || path[length - 1] == '/' ? length + 1 : length;
        }
    }
    dir[cut] = '\0';
    VolumeId vol = Dos::kVolDf0;
    char resolved[Dos::kMaxPath];
    DirEntry entry{};
    u32 error = 0;
    if (!locate(d, b, dir, vol, resolved, entry, error, process) || !entry.is_dir) {
        return 0;
    }
    char canonical[Dos::kMaxPath];
    fs_canonical(d, vol, resolved, canonical);
    u32 lock = 0;
    return alloc_user_lock(d, b, canonical, entry, SHARED_LOCK, lock, 0) ? lock : 0;
}

// GetProgramDir: the lock of the running program's directory.
void DosOps::get_program_dir(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 lock = b.r32(d.cur().process + pr_HomeDir);
    if (b.ok()) {
        native::set_result(m, lock);
    }
}

// SetProgramDir: sets it and returns the old one.
void DosOps::set_program_dir(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 old = b.r32(d.cur().process + pr_HomeDir);
    b.w32(d.cur().process + pr_HomeDir, m.cpu.d[1]);
    if (b.ok()) {
        native::set_result(m, old);
    }
}

void DosOps::get_program_name(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    get_cli_bstr(d, b, cli_CommandName, m.cpu.d[1], m.cpu.d[2]);
}

void DosOps::set_prompt(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    set_cli_bstr(d, b, cli_Prompt, m.cpu.d[1]);
}

void DosOps::get_prompt(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    get_cli_bstr(d, b, cli_Prompt, m.cpu.d[1], m.cpu.d[2]);
}

void DosOps::check_signal(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    Dos::ProcContext& p = d.cur();
    const u32 mask = m.cpu.d[1];
    const u32 recvd = b.r32(p.process + TC_SIGRECVD);
    const u32 hit = recvd & mask;
    if (hit != 0) {
        b.w32(p.process + TC_SIGRECVD, recvd & ~hit);
    }
    if (b.ok()) {
        native::set_result(m, hit);
    }
}

u32 DosOps::dos_object_size(u32 type) {
    switch (type) {
    case DOS_FILEHANDLE: return fh_SIZEOF;
    case DOS_EXALLCONTROL: return eac_SIZEOF;
    case DOS_FIB: return fib_SIZEOF;
    case DOS_STDPKT: return sp_SIZEOF;
    case DOS_CLI: return cli_SIZEOF + 4 * kCliNameBytes;
    case DOS_RDARGS: return RDA_SIZEOF;
    default: return 0;
    }
}

void DosOps::alloc_dos_object(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 type = m.cpu.d[1];
    const u32 bytes = dos_object_size(type);
    if (bytes == 0) {
        fail(d, b, ERROR_BAD_NUMBER, 0);
        return;
    }
    const u32 at = d.exec_->alloc_mem(bytes, MEMF_PUBLIC | MEMF_CLEAR);
    if (at == 0) {
        fail(d, b, ERROR_NO_FREE_STORE, 0);
        return;
    }
    if (type == DOS_STDPKT) {
        b.w32(at + sp_Msg + LN_NAME, at + sp_Pkt);
        b.w16(at + sp_Msg + mn_Length, dp_SIZEOF);
        b.w32(at + sp_Pkt + dp_Link, at + sp_Msg);
    }
    if (type == DOS_CLI) {
        u32 name_at = at + cli_SIZEOF;
        for (const u32 field : kCliNameFields) {
            b.w32(at + field, name_at >> 2);
            name_at += kCliNameBytes;
        }
        b.w32(at + cli_FailLevel, kFailLevel);
    }
    if (b.ok()) {
        native::set_result(m, at);
    }
}

void DosOps::free_dos_object(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    const u32 ptr = m.cpu.d[2];
    if (ptr == 0) {
        return;
    }
    const u32 bytes = dos_object_size(m.cpu.d[1]);
    if (bytes == 0) {
        return;
    }
    d.exec_->free_mem(native::guest_address(m, ptr), bytes);
}

}
