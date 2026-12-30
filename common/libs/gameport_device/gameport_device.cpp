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

#include "gameport_device.hpp"

namespace hombre {

using m68k::Machine;
using native::Bus;
using native::LogLine;
using namespace ndk;

namespace {

// True when the unit has a read waiting for an event.
bool read_waiting(const PendingReads& reads, u32 unit) {
    PendingReads::Read read{};
    return reads.first(unit, read);
}

}  // namespace

struct GameportOps {
    static GameportDevice& of(void* ctx) { return *static_cast<GameportDevice*>(ctx); }

    static void open(void* ctx, Machine& m) {
        GameportDevice& d = of(ctx);
        Bus b(m);
        const u32 unit = m.cpu.d[0];
        const u32 io_raw = m.cpu.a[1];
        const u32 dev = m.cpu.a[6];
        if (native::guest_address(m, io_raw) == 0) {
            native::fault_null(b);
            return;
        }
        if (unit >= GameportDevice::kUnitCount) {
            native::fail_open(b, io_raw);
            return;
        }
        native::count_open(b, dev);
        b.w32(io_raw + io_Unit, d.units_base_ + unit * GameportDevice::kUnitSize);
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
        GameportDevice& d = of(ctx);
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

        const u32 span = GameportDevice::kUnitCount * GameportDevice::kUnitSize;
        if (unit_val < d.units_base_ || unit_val >= d.units_base_ + span ||
            ((unit_val - d.units_base_) % GameportDevice::kUnitSize) != 0) {
            native::complete_now(*d.exec_, b, io_raw, flags, IOERR_OPENFAIL);
            return;
        }
        const u32 unit = (unit_val - d.units_base_) / GameportDevice::kUnitSize;

        switch (cmd) {
        case GPD_ASKCTYPE: {
            if (length < 1) {
                native::complete_now(*d.exec_, b, io_raw, flags, IOERR_BADLENGTH);
                return;
            }
            b.w8(data, d.ports_[unit].type());
            if (!b.ok()) {
                return;
            }
            b.w32(io_raw + io_Actual, 1);
            native::complete_now(*d.exec_, b, io_raw, flags, 0);
            return;
        }
        case GPD_SETCTYPE: {
            if (length < 1) {
                native::complete_now(*d.exec_, b, io_raw, flags, IOERR_BADLENGTH);
                return;
            }
            const u8 type = static_cast<u8>(b.r8(data));
            if (!b.ok()) {
                return;
            }
            if (!GamePort::is_type(type)) {
                native::complete_now(*d.exec_, b, io_raw, flags, GPDERR_SETCTYPE);
                return;
            }
            d.ports_[unit].set_type(type, d.stick_(d.ctx_, unit + 1));
            native::complete_now(*d.exec_, b, io_raw, flags, 0);
            return;
        }
        case GPD_ASKTRIGGER: {
            if (length < GPT_SIZEOF) {
                native::complete_now(*d.exec_, b, io_raw, flags, IOERR_BADLENGTH);
                return;
            }
            const GamePortTrigger& t = d.ports_[unit].trigger();
            b.w16(data + gpt_Keys, t.keys);
            b.w16(data + gpt_Timeout, t.timeout);
            b.w16(data + gpt_XDelta, t.x_delta);
            b.w16(data + gpt_YDelta, t.y_delta);
            if (!b.ok()) {
                return;
            }
            b.w32(io_raw + io_Actual, GPT_SIZEOF);
            native::complete_now(*d.exec_, b, io_raw, flags, 0);
            return;
        }
        case GPD_SETTRIGGER: {
            if (length < GPT_SIZEOF) {
                native::complete_now(*d.exec_, b, io_raw, flags, IOERR_BADLENGTH);
                return;
            }
            GamePortTrigger t{};
            t.keys = static_cast<u16>(b.r16(data + gpt_Keys));
            t.timeout = static_cast<u16>(b.r16(data + gpt_Timeout));
            t.x_delta = static_cast<u16>(b.r16(data + gpt_XDelta));
            t.y_delta = static_cast<u16>(b.r16(data + gpt_YDelta));
            if (!b.ok()) {
                return;
            }
            d.ports_[unit].set_trigger(t);
            native::complete_now(*d.exec_, b, io_raw, flags, 0);
            return;
        }
        case CMD_CLEAR:
            d.ports_[unit].clear();
            native::complete_now(*d.exec_, b, io_raw, flags, 0);
            return;
        case CMD_FLUSH: {
            PendingReads::Read read{};
            while (d.reads_.first(unit, read) && d.reads_.remove(read.request)) {
                b.w8(read.request + io_Error, static_cast<u8>(IOERR_ABORTED));
                if (b.ok()) {
                    d.exec_->reply_message(read.request);
                }
            }
            native::complete_now(*d.exec_, b, io_raw, flags, 0);
            return;
        }
        case CMD_RESET:
        case CMD_START:
        case CMD_STOP:
            native::complete_now(*d.exec_, b, io_raw, flags, 0);
            return;
        case GPD_READEVENT: {
            if (length / ie_SIZEOF == 0) {
                native::complete_now(*d.exec_, b, io_raw, flags, IOERR_BADLENGTH);
                return;
            }
            if (d.ports_[unit].count() != 0 && !read_waiting(d.reads_, unit)) {
                d.fill(b, io_raw, unit);
                native::complete_now(*d.exec_, b, io_raw, flags, 0);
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
            read.unit = unit;
            if (!d.reads_.add(read)) {
                native::complete_now(*d.exec_, b, io_raw, flags, -1);
            }
            return;
        }
        default:
            native::complete_now(*d.exec_, b, io_raw, flags, IOERR_NOCMD);
            return;
        }
    }

    static void abort_io(void* ctx, Machine& m) {
        GameportDevice& d = of(ctx);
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

constexpr NativeVector kGameportVectors[] = {
    {GameportOps::open, "Open"},
    {GameportOps::close, "Close"},
    {nullptr, "Expunge"},
    {nullptr, "Reserved"},
    {GameportOps::begin_io, "BeginIO"},
    {GameportOps::abort_io, "AbortIO"},
};

}  // namespace

bool GameportDevice::init(Machine& m, Exec& exec, StickFn stick, void* ctx) {
    m_ = &m;
    exec_ = &exec;
    stick_ = stick;
    ctx_ = ctx;
    base_ = 0;
    units_base_ = 0;
    reads_.clear();
    for (u32 i = 0; i < kUnitCount; ++i) {
        ports_[i].set_type(GamePort::kNone, 0);
    }

    constexpr u32 pos_size = LIB_SIZE + kUnitCount * kUnitSize;
    base_ = exec.make_native_device("gameport.device", kHombreLibVersion, kGameportVectors,
                                    sizeof kGameportVectors / sizeof kGameportVectors[0], this,
                                    pos_size);
    if (base_ == 0) {
        m_ = nullptr;
        exec_ = nullptr;
        return false;
    }
    units_base_ = base_ + LIB_SIZE;
    ports_[0].set_type(GamePort::kMouse, 0);
    ports_[1].set_type(GamePort::kNone, 0);
    return exec.add_timer_drop_hook(&GameportOps::drop_hook, this);
}

void GameportDevice::fill(native::Bus& b, u32 request, u32 unit) {
    const u32 length = b.r32(request + io_Length);
    const u32 data = b.r32(request + io_Data);
    if (!b.ok()) {
        return;
    }
    const u32 room = length / ie_SIZEOF;
    const u32 have = ports_[unit].count();
    const u32 want = room < have ? room : have;

    u32 filled = 0;
    GamePortEvent event{};
    while (filled < want && ports_[unit].take(event)) {
        InputEventData e{};
        e.ie_class = IECLASS_RAWMOUSE;
        e.subclass = static_cast<u8>(unit);
        e.code = event.code;
        e.qualifier = event.qualifier;
        e.x = event.x;
        e.y = event.y;
        write_input_event(b, data + filled * ie_SIZEOF, e, event.frames, 0, 0);
        ++filled;
    }
    for (u32 i = 0; i + 1 < filled; ++i) {
        b.w32(data + i * ie_SIZEOF + ie_NextEvent, data + (i + 1) * ie_SIZEOF);
    }
    b.w32(request + io_Actual, filled * ie_SIZEOF);
    b.w8(request + io_Error, 0);
}

void GameportDevice::serve(u32 unit) {
    PendingReads::Read read{};
    while (ports_[unit].count() != 0 && reads_.first(unit, read)) {
        reads_.remove(read.request);
        if (exec_->scheduler().find(read.task) < 0) {
            continue;  // the task that issued the read is gone
        }
        const m68k::CpuState saved = m_->cpu;
        m_->cpu.exit = m68k::ExitReason::None;
        Bus b(*m_);
        fill(b, read.request, unit);
        const bool faulted = !b.ok();
        m_->cpu = saved;
        if (faulted) {
            LogLine().text("gameport: a read's buffer is gone").send();
            continue;
        }
        exec_->reply_timer_message(read.request);
    }
}

void GameportDevice::tick() {
    if (m_ == nullptr || exec_ == nullptr) {
        return;
    }
    const u64 frame = g_video_timing.at(exec_->now_us()).frames;
    for (u32 unit = 0; unit < kUnitCount; ++unit) {
        ports_[unit].sample(stick_(ctx_, unit + 1), frame);
        serve(unit);
    }
}

void GameportDevice::drop_requests_of(u32 task) { reads_.drop_task(task); }

}  // namespace hombre