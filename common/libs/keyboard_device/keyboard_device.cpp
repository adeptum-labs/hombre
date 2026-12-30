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

#include "keyboard_device.hpp"

namespace hombre {

using m68k::Machine;
using native::Bus;
using native::LogLine;
using namespace ndk;

namespace {

// The qualifier bits a key event keeps: the shifts and the numeric pad.
constexpr u16 kKeyQualifierMask = 0x0103;

constexpr u64 kMicroPerSec = 1000000;

// What a program's handler calls to hand a key on: the handshake that lets
// the keyboard send the next, and a mark that it was called.
constexpr u16 kPassedOn[] = {
    0x08F9, 0x0006, 0x00BF, 0xEE01,  // bset #6,$BFEE01
    0x4A39, 0x00BF, 0xEE01,          // tst.b $BFEE01, three times
    0x4A39, 0x00BF, 0xEE01,
    0x4A39, 0x00BF, 0xEE01,
    0x08B9, 0x0006, 0x00BF, 0xEE01,  // bclr #6,$BFEE01
    0x50D1,                          // st (a1)
    0x7000,                          // moveq #0,d0
    0x4E75};                         // rts

// struct Interrupt: its Node, then is_Data and is_Code.
constexpr u32 kIsData = 14;
constexpr u32 kIsCode = 18;

}  // namespace

struct KeyboardOps {
    static KeyboardDevice& of(void* ctx) { return *static_cast<KeyboardDevice*>(ctx); }

    static void open(void* ctx, Machine& m) {
        KeyboardDevice& d = of(ctx);
        Bus b(m);
        const u32 unit = m.cpu.d[0];
        const u32 io_raw = m.cpu.a[1];
        const u32 dev = m.cpu.a[6];
        if (native::guest_address(m, io_raw) == 0) {
            native::fault_null(b);
            return;
        }
        if (unit != 0) {
            native::fail_open(b, io_raw);
            return;
        }
        native::count_open(b, dev);
        b.w32(io_raw + io_Unit, d.units_base_);
        b.w8(io_raw + io_Error, 0);
        if (b.ok()) {
            native::set_result(m, 0);
        }
    }

    static void close(void*, Machine& m) {
        Bus b(m);
        const u32 io_raw = m.cpu.a[1];
        const u32 dev = m.cpu.a[6];
        native::count_close(b, dev);
        if (native::guest_address(m, io_raw) != 0) {
            b.w32(io_raw + io_Unit, 0);
        }
        native::set_result(m, 0);
    }

    static void begin_io(void* ctx, Machine& m) {
        KeyboardDevice& d = of(ctx);
        Bus b(m);
        const u32 io_raw = m.cpu.a[1];
        if (native::guest_address(m, io_raw) == 0) {
            native::fault_null(b);
            return;
        }
        const u16 cmd = static_cast<u16>(b.r16(io_raw + io_Command));
        const u8 flags = static_cast<u8>(b.r8(io_raw + io_Flags));
        const u32 unit_val = b.r32(io_raw + io_Unit);
        const u32 length = b.r32(io_raw + io_Length);
        const u32 data = b.r32(io_raw + io_Data);
        if (!b.ok()) {
            return;
        }
        b.w8(io_raw + io_Error, 0);

        if (unit_val != d.units_base_) {
            native::complete_now(*d.exec_, b, io_raw, flags, IOERR_OPENFAIL);
            return;
        }

        switch (cmd) {
        case KBD_READMATRIX: {
            u8 matrix[16];
            d.matrix_(d.ctx_, matrix);
            const u32 want = length < 16 ? length : 16;
            for (u32 i = 0; i < want; ++i) {
                b.w8(data + i, matrix[i]);
            }
            if (!b.ok()) {
                return;
            }
            b.w32(io_raw + io_Actual, want);
            native::complete_now(*d.exec_, b, io_raw, flags, 0);
            return;
        }
        case KBD_READEVENT: {
            if (length < ie_SIZEOF) {
                native::complete_now(*d.exec_, b, io_raw, flags, IOERR_BADLENGTH);
                return;
            }
            b.w8(io_raw + io_Flags, flags & ~IOF_QUICK);
            b.w8(io_raw + LN_TYPE, NT_MESSAGE);
            if (!b.ok()) {
                return;
            }
            PendingReads::Read read{};
            read.request = native::guest_address(m, io_raw);
            read.task = d.exec_->this_task();
            read.unit = 0;
            if (!d.reads_.add(read)) {
                native::complete_now(*d.exec_, b, io_raw, flags, -1);
            }
            return;
        }
        case KBD_ADDRESETHANDLER:
        case KBD_REMRESETHANDLER:
        case KBD_RESETHANDLERDONE:
        case CMD_CLEAR:
        case CMD_RESET:
        case CMD_START:
        case CMD_STOP:
            native::complete_now(*d.exec_, b, io_raw, flags, 0);
            return;
        case CMD_FLUSH: {
            PendingReads::Read read{};
            while (d.reads_.first(0, read) && d.reads_.remove(read.request)) {
                b.w8(read.request + io_Error, static_cast<u8>(IOERR_ABORTED));
                if (b.ok()) {
                    d.exec_->reply_message(read.request);
                }
            }
            native::complete_now(*d.exec_, b, io_raw, flags, 0);
            return;
        }
        default:
            native::complete_now(*d.exec_, b, io_raw, flags, IOERR_NOCMD);
            return;
        }
    }

    static void abort_io(void* ctx, Machine& m) {
        KeyboardDevice& d = of(ctx);
        Bus b(m);
        const u32 io_raw = m.cpu.a[1];
        if (native::guest_address(m, io_raw) == 0) {
            native::fault_null(b);
            return;
        }
        const u32 req = native::guest_address(m, io_raw);
        if (d.reads_.remove(req)) {
            b.w8(req + io_Error, static_cast<u8>(IOERR_ABORTED));
            if (b.ok()) {
                d.exec_->reply_message(req);
            }
            if (b.ok()) {
                native::set_result(m, 0);
            }
            return;
        }
        native::set_result(m, static_cast<u32>(-1));
    }

    static void drop_hook(void* ctx, u32 task) { of(ctx).drop_requests_of(task); }
};

namespace {

constexpr NativeVector kKeyboardVectors[] = {
    {KeyboardOps::open, "Open"},
    {KeyboardOps::close, "Close"},
    {nullptr, "Expunge"},
    {nullptr, "Reserved"},
    {KeyboardOps::begin_io, "BeginIO"},
    {KeyboardOps::abort_io, "AbortIO"},
};

}  // namespace

bool KeyboardDevice::init(Machine& m, Exec& exec, MatrixFn matrix, void* ctx) {
    m_ = &m;
    exec_ = &exec;
    matrix_ = matrix;
    ctx_ = ctx;
    base_ = 0;
    units_base_ = 0;
    system_interrupt_ = 0;
    passed_flag_ = 0;
    reads_.clear();

    // The Interrupt ciaa.resource owns the serial port with lies here too:
    // its Node, the byte its code marks and the code itself.
    constexpr u32 kKeysSize = 22 + 2 + sizeof kPassedOn;
    constexpr u32 pos_size = LIB_SIZE + kUnitSize + kKeysSize;
    base_ = exec.make_native_device("keyboard.device", kHombreLibVersion, kKeyboardVectors,
                                    sizeof kKeyboardVectors / sizeof kKeyboardVectors[0], this,
                                    pos_size);
    if (base_ == 0) {
        m_ = nullptr;
        exec_ = nullptr;
        return false;
    }
    units_base_ = base_ + LIB_SIZE;
    const u32 interrupt = units_base_ + kUnitSize;
    const u32 flag = interrupt + 22;
    const u32 code = flag + 2;
    u32 name = 0;
    m_->mem.read32(base_ + LN_NAME, name);
    m_->mem.write8(interrupt + LN_TYPE, NT_INTERRUPT);
    m_->mem.write32(interrupt + LN_NAME, name);
    m_->mem.write32(interrupt + kIsData, flag);
    m_->mem.write32(interrupt + kIsCode, code);
    m_->mem.write8(flag, 0);
    for (u32 i = 0; i < sizeof kPassedOn / sizeof kPassedOn[0]; ++i) {
        m_->mem.write16(code + i * 2, kPassedOn[i]);
    }
    system_interrupt_ = interrupt;
    passed_flag_ = flag;
    return exec.add_timer_drop_hook(&KeyboardOps::drop_hook, this);
}

void KeyboardDevice::key(u8 code, u16 qualifier) {
    if (m_ == nullptr || exec_ == nullptr) {
        return;
    }
    PendingReads::Read read{};
    while (reads_.first(0, read)) {
        reads_.remove(read.request);
        if (exec_->scheduler().find(read.task) < 0) {
            continue;  // the task that issued the read is gone
        }
        const m68k::CpuState saved = m_->cpu;
        m_->cpu.exit = m68k::ExitReason::None;
        Bus b(*m_);
        const u32 data = b.r32(read.request + io_Data);
        InputEventData e{};
        e.ie_class = IECLASS_RAWKEY;
        e.code = code;
        e.qualifier = static_cast<u16>(qualifier & kKeyQualifierMask);
        const u64 now = exec_->now_us();
        write_input_event(b, data, e, static_cast<u32>(now / kMicroPerSec),
                          static_cast<u32>(now % kMicroPerSec), 0);
        b.w32(read.request + io_Actual, ie_SIZEOF);
        b.w8(read.request + io_Error, 0);
        const bool faulted = !b.ok();
        m_->cpu = saved;
        if (faulted) {
            LogLine().text("keyboard: a read's buffer is gone").send();
            continue;
        }
        exec_->reply_timer_message(read.request);
        return;  // one key answers the oldest read
    }
}

void KeyboardDevice::drop_requests_of(u32 task) { reads_.drop_task(task); }

}  // namespace hombre