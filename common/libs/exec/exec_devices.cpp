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

#include "exec_internal.hpp"

namespace hombre {

using namespace exec_detail;

// --- devices -------------------------------------------------------------

// The function at vector lvo of the library at base, with the registers
// of args and A6 the base: a native vector straight from C++, any other
// as a nested run of 68000 code. what names the kind of call in the log
// line of calls nested too deep. A native vector called too deep for the
// count or the host stack fails; when soft, the run goes on, so that a
// caller in C++ can give up the work it was doing.
bool ExecOps::call_vector(Exec& e, Bus& b, u32 base, u32 lvo, const LibraryCall& args,
                          u32& d0_out, const char* what, bool soft,
                          u32* d1_out) {
    CpuState& cpu = e.m_->cpu;
    if (native::run_ended(*e.m_)) {
        b.stop();
        return false;
    }
    const u32 vec = base - lvo;
    (void)b.r32(vec);
    if (!b.ok()) {
        return false;
    }
    const auto load = [&] {
        for (u32 i = 0; i < 8; ++i) {
            cpu.d[i] = args.d[i];
        }
        for (u32 i = 0; i < 6; ++i) {
            cpu.a[i] = args.a[i];
        }
        cpu.a[6] = base;
    };
    u32 target = 0;
    u16 line = 0;
    if (native_line(e, vec, target, line)) {
        u32 saved_d[8];
        u32 saved_a[8];
        for (u32 i = 0; i < 8; ++i) {
            saved_d[i] = cpu.d[i];
            saved_a[i] = cpu.a[i];
        }
        const u16 id = static_cast<u16>(line & 0x0FFFu);
        // A vector may name any native, OpenDevice itself included, so
        // direct calls nest under the same limit as calls into 68000
        // code.
        if (e.call_depth_ >= kMaxCallDepth || host_stack_short(*e.m_)) {
            LogLine().text("exec: ").text(what).text(" calls nested too deep").send();
            if (!soft) {
                end_run(*e.m_, ExitReason::Unimplemented);
                b.stop();
            }
            return false;
        }
        const ExitReason before = cpu.exit;
        // Outside any run, an exit is what the last one left: a native
        // would take it for its own run's and set no result.
        const bool outside = e.m_->jit->run_depth() == 0;
        const ExitReason during = outside ? ExitReason::None : before;
        cpu.exit = during;
        load();
        ++e.call_depth_;
        const bool called = call_aline(e, target, id);
        --e.call_depth_;
        if (called) {
            // Only an exit the call itself set means the run ended in it.
            if (cpu.exit != during) {
                b.stop();
                return false;
            }
            cpu.exit = before;
            d0_out = cpu.d[0];
            if (d1_out != nullptr) {
                *d1_out = cpu.d[1];
            }
            for (u32 i = 0; i < 8; ++i) {
                cpu.d[i] = saved_d[i];
                cpu.a[i] = saved_a[i];
            }
            return true;
        }
        cpu.exit = before;
        for (u32 i = 0; i < 8; ++i) {
            cpu.d[i] = saved_d[i];
            cpu.a[i] = saved_a[i];
        }
    }
    GuestCall call(e.call_depth_, b);
    load();
    if (!call.run(vec)) {
        return false;
    }
    d0_out = call.d0();
    if (d1_out != nullptr) {
        *d1_out = call.d1();
    }
    return true;
}

// Whether the vector at vec leads to an A-line call and RTS, on the
// vector itself or where it jumps to: such a function runs straight from
// C++. Sets where it is and its A-line word.
bool ExecOps::native_line(const Exec& e, u32 vec, u32& target, u16& line) {
    const GuestMemory& mem = e.m_->mem;
    u32 code = 0;
    if ((vec & 1) != 0 || !mem.read32(vec, code)) {
        return false;
    }
    target = vec;
    if ((code >> 16) == native::kJmpAbsL) {
        if (!mem.read32(vec + 2, target) || (target & 1) != 0 || !mem.read32(target, code)) {
            return false;
        }
    }
    line = static_cast<u16>(code >> 16);
    return (line & 0xF000u) == native::kALine && (code & 0xFFFFu) == native::kRts;
}

// Runs native id as the A-line at target runs it, with the program
// counter past it. A native that ends the run keeps the one it set.
bool ExecOps::call_aline(Exec& e, u32 target, u16 id) {
    CpuState& cpu = e.m_->cpu;
    const u32 pc = cpu.pc;
    const ExitReason before = cpu.exit;
    cpu.pc = target + 2;
    const bool called = e.m_->jit->call_native(id);
    if (cpu.exit == before) {
        cpu.pc = pc;
    }
    return called;
}

bool ExecOps::call_device_vector(Exec& e, Bus& b, u32 dev, u32 lvo, u32 d0, u32 d1, u32 a1,
                                 u32& d0_out) {
    LibraryCall args;
    const CpuState& cpu = e.m_->cpu;
    for (u32 i = 0; i < 8; ++i) {
        args.d[i] = cpu.d[i];
    }
    for (u32 i = 0; i < 6; ++i) {
        args.a[i] = cpu.a[i];
    }
    args.d[0] = d0;
    args.d[1] = d1;
    args.a[1] = a1;
    if (lvo == dev_lvo::BeginIO || lvo == dev_lvo::AbortIO) {
        return call_vector(e, b, dev, lvo, args, d0_out, "device", false);
    }
    const ForbidScope alone(e);  // Open, Close and Expunge
    return call_vector(e, b, dev, lvo, args, d0_out, "device", false);
}

bool ExecOps::is_queued_on_port(Bus& b, u32 port, u32 target) {
    Machine& m = b.machine();
    const u32 target_addr = native::guest_address(m, target);
    const u32 list = port + mp_MsgList;
    u32 n = b.r32(list + LH_HEAD);
    for (u32 count = 0; count < kMaxQueued; ++count) {
        const u32 succ = b.r32(n + LN_SUCC);
        if (!b.ok() || succ == 0) {
            return false;
        }
        if (native::guest_address(m, n) == target_addr) {
            return true;
        }
        n = succ;
    }
    return false;
}

u32 ExecOps::wait_io(Exec& e, Bus& b, u32 io_raw) {
    Machine& m = b.machine();
    if (native::guest_address(m, io_raw) == 0) {
        fault_null(b);
        return 0;
    }
    const u32 flags = b.r8(io_raw + io_Flags);
    if (!b.ok()) {
        return 0;
    }
    if ((flags & IOF_QUICK) != 0) {
        return sign_extend_byte(b.r8(io_raw + io_Error));
    }
    const u32 port = b.r32(io_raw + mn_ReplyPort);
    if (!b.ok()) {
        return 0;
    }
    for (;;) {
        e.expire_timers();
        if (m.cpu.exit != ExitReason::None) {
            b.stop();
            return 0;
        }
        const u32 type = b.r8(io_raw + LN_TYPE);
        if (!b.ok()) {
            return 0;
        }
        if (type == NT_REPLYMSG) {
            break;
        }
        if (native::guest_address(m, port) == 0) {
            fault_null(b);
            return 0;
        }
        const u32 sig_bit = b.r8(port + mp_SigBit);
        if (!b.ok()) {
            return 0;
        }
        const u32 mask = sig_bit < 32 ? (1u << sig_bit) : 0;
        if (wait_signals(e, b, mask) == 0 || !b.ok()) {
            return 0;
        }
    }
    if (native::guest_address(m, port) != 0 && is_queued_on_port(b, port, io_raw)) {
        remove(b, io_raw);
    }
    return sign_extend_byte(b.r8(io_raw + io_Error));
}

// Whether the device named leaf is never loaded from disk: the disk's
// serial.device drives the serial port of an Amiga, which is not here,
// and its Open runs into code that is not there either. It stays no
// device, as it was before devices came from DEVS:.
bool ExecOps::kept_from_disk(const char* leaf) {
    for (const char* name : {"serial.device"}) {
        if (same_name_nocase(leaf, name)) {
            return true;
        }
    }
    return false;
}

// The record of the device named leaf while a task loads it, or null.
Exec::DeviceLoad* ExecOps::device_load(Exec& e, const char* leaf) {
    for (Exec::DeviceLoad& load : e.device_loads_) {
        if (load.loading && same_name_text(load.leaf, leaf)) {
            return &load;
        }
    }
    return nullptr;
}

// The device named leaf into dev, loaded from DEVS: (or from the path
// name gives) once: an open from another task while one task loads it
// waits for that and looks again, and one from the loading task itself,
// as from the device's own init, gets nothing. dev is 0 when there is
// no device; false when the run ended.
bool ExecOps::load_device(Exec& e, Bus& b, const char* name, const char* leaf, bool has_device,
                          u32& dev) {
    dev = 0;
    const u32 me = e.task_;
    if (Exec::DeviceLoad* busy = device_load(e, leaf)) {
        const u32 loader = busy->task;
        if (loader == me) {
            LogLine().text("exec: ").text(leaf).text(" opened while it is being loaded").send();
            return true;
        }
        const auto still = [&] {
            return busy->loading && busy->task == loader && same_name_text(busy->leaf, leaf);
        };
        // As in provide, several processors make this one block.
        while (still() && e.slot_of(loader) >= 0) {
            if ((e.multi_ || !e.yield_in_native()) && !e.sleep_turn(kProviderWaitUs)) {
                // Given up: with an exit set the open goes no further,
                // without one there is no device.
                return b.ok() && e.m_->cpu.exit == ExitReason::None;
            }
        }
        if (still()) {
            if (e.slot_of(loader) >= 0) {
                return b.ok();
            }
            // The task that was loading it is gone; this one loads it.
            busy->loading = false;
        }
        dev = find_name(b, e.base_ + DeviceList, leaf);
        if (dev != 0 || !b.ok()) {
            return b.ok();
        }
    }
    if (e.load_depth_ >= kMaxLoadDepth) {
        LogLine().text("exec: devices nested too deep to load ").text(name).send();
        return true;
    }
    Exec::DeviceLoad* record = nullptr;
    for (Exec::DeviceLoad& load : e.device_loads_) {
        if (!load.loading) {
            record = &load;
            break;
        }
    }
    if (record != nullptr) {
        u32 n = 0;
        for (; leaf[n] != '\0' && n + 1 < sizeof record->leaf; ++n) {
            record->leaf[n] = leaf[n];
        }
        record->leaf[n] = '\0';
        record->loading = true;
        record->task = me;
    }
    char path[kMaxName + 8];
    named_path(name, has_device, "DEVS:", path);
    ++e.load_depth_;
    const bool loaded = load_library(e, b, path);
    --e.load_depth_;
    if (record != nullptr) {
        record->loading = false;
        record->task = 0;
    }
    if (!b.ok()) {
        return false;
    }
    if (loaded) {
        dev = find_name(b, e.base_ + DeviceList, leaf);
    }
    return b.ok();
}

void ExecOps::open_device_lvo(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    const u32 name_raw = m.cpu.a[0];
    const u32 unit = m.cpu.d[0];
    const u32 io_raw = m.cpu.a[1];
    const u32 flags = m.cpu.d[1];
    if (native::guest_address(m, name_raw) == 0 || native::guest_address(m, io_raw) == 0) {
        fault_null(b);
        return;
    }
    char name[kMaxName];
    if (!b.string(name_raw, name, sizeof name)) {
        if (b.ok()) {
            LogLine().text("exec: device name too long").send();
            open_device_fail(b, m, io_raw);
        }
        return;
    }
    const char* leaf = name;
    bool has_device = false;
    for (const char* p = name; *p != '\0'; ++p) {
        if (*p == ':' || *p == '/') {
            has_device = has_device || *p == ':';
            leaf = p + 1;
        }
    }
    u32 dev = find_name(b, e.base_ + DeviceList, leaf);
    if (!b.ok()) {
        return;
    }
    // A device not in the list comes from DEVS: as a library from LIBS:.
    if (dev == 0 && e.loader_.load != nullptr && !kept_from_disk(leaf) &&
        !load_device(e, b, name, leaf, has_device, dev)) {
        return;
    }
    if (dev == 0) {
        LogLine().text("exec: no device ").text(name).send();
        open_device_fail(b, m, io_raw);
        return;
    }
    b.w32(io_raw + io_Device, dev);
    b.w8(io_raw + io_Error, 0);
    if (!b.ok()) {
        return;
    }
    u32 d0_out = 0;
    if (!call_device_vector(e, b, dev, dev_lvo::Open, unit, flags, io_raw, d0_out)) {
        return;
    }
    const u32 err = sign_extend_byte(b.r8(io_raw + io_Error));
    if (b.ok()) {
        native::set_result(m, err);
    }
}

void ExecOps::close_device_lvo(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    const u32 io_raw = m.cpu.a[1];
    if (native::guest_address(m, io_raw) == 0) {
        return;
    }
    const u32 dev = b.r32(io_raw + io_Device);
    if (!b.ok()) {
        return;
    }
    u32 seglist = 0;
    if (native::guest_address(m, dev) != 0) {
        if (!call_device_vector(e, b, dev, dev_lvo::Close, 0, 0, io_raw, seglist)) {
            return;
        }
    }
    b.w32(io_raw + io_Device, 0);
    // A device that expunged on its last close gives its seglist back.
    unload_expunged(e, seglist);
}

// AddDevice(device A1): a device its own init made, as one without
// RTF_AUTOINIT does, goes on DeviceList by its priority with its
// vectors summed.
void ExecOps::add_device_lvo(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    const u32 dev = m.cpu.a[1];
    if (native::guest_address(m, dev) == 0) {
        fault_null(b);
        return;
    }
    b.w8(dev + LN_TYPE, NT_DEVICE);
    b.w8(dev + LIB_FLAGS, b.r8(dev + LIB_FLAGS) | LIBF_CHANGED);
    sum_library(b, dev);
    enqueue(b, e.base_ + DeviceList, dev);
}

// RemDevice(device A1): the device's Expunge vector asks it to remove
// itself; the seglist it gives back when it did is unloaded when exec
// loaded it.
void ExecOps::rem_device_lvo(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    const u32 dev = m.cpu.a[1];
    if (native::guest_address(m, dev) == 0) {
        fault_null(b);
        return;
    }
    u32 seglist = 0;
    if (call_device_vector(e, b, dev, dev_lvo::Expunge, 0, 0, dev, seglist)) {
        unload_expunged(e, seglist);
        native::set_result(m, seglist);
    }
}

// RemLibrary: its Expunge vector asks the library to remove itself, as a
// device's does; what it gives back when it did is unloaded when exec
// loaded it.
void ExecOps::rem_library_lvo(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    const u32 lib = m.cpu.a[1];
    if (native::guest_address(m, lib) == 0) {
        fault_null(b);
        return;
    }
    u32 seglist = 0;
    if (call_device_vector(e, b, lib, lib_lvo::Expunge, 0, 0, lib, seglist)) {
        unload_expunged(e, seglist);
        native::set_result(m, seglist);
    }
}

void ExecOps::do_io_lvo(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    const u32 io_raw = m.cpu.a[1];
    if (native::guest_address(m, io_raw) == 0) {
        fault_null(b);
        return;
    }
    const u32 dev = b.r32(io_raw + io_Device);
    if (!b.ok()) {
        return;
    }
    if (native::guest_address(m, dev) == 0) {
        fault_null(b);
        return;
    }
    b.w8(io_raw + io_Flags, IOF_QUICK);
    b.w8(io_raw + LN_TYPE, NT_MESSAGE);
    if (!b.ok()) {
        return;
    }
    u32 d0_out = 0;
    if (!call_device_vector(e, b, dev, dev_lvo::BeginIO, 0, 0, io_raw, d0_out)) {
        return;
    }
    const u32 flags = b.r8(io_raw + io_Flags);
    if (!b.ok()) {
        return;
    }
    if ((flags & IOF_QUICK) != 0) {
        const u32 err = sign_extend_byte(b.r8(io_raw + io_Error));
        if (b.ok()) {
            native::set_result(m, err);
        }
        return;
    }
    const u32 err = wait_io(e, b, io_raw);
    if (b.ok()) {
        native::set_result(m, err);
    }
}

void ExecOps::send_io_lvo(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    const u32 io_raw = m.cpu.a[1];
    if (native::guest_address(m, io_raw) == 0) {
        fault_null(b);
        return;
    }
    const u32 dev = b.r32(io_raw + io_Device);
    if (!b.ok()) {
        return;
    }
    if (native::guest_address(m, dev) == 0) {
        fault_null(b);
        return;
    }
    b.w8(io_raw + io_Flags, 0);
    b.w8(io_raw + LN_TYPE, NT_MESSAGE);
    if (!b.ok()) {
        return;
    }
    u32 d0_out = 0;
    (void)call_device_vector(e, b, dev, dev_lvo::BeginIO, 0, 0, io_raw, d0_out);
}

void ExecOps::check_io_lvo(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    const u32 io_raw = m.cpu.a[1];
    if (native::guest_address(m, io_raw) == 0) {
        fault_null(b);
        return;
    }
    e.expire_timers();
    if (m.cpu.exit != ExitReason::None) {
        return;
    }
    const u32 flags = b.r8(io_raw + io_Flags);
    const u32 type = b.r8(io_raw + LN_TYPE);
    if (!b.ok()) {
        return;
    }
    const bool done = (flags & IOF_QUICK) != 0 || type == NT_REPLYMSG;
    native::set_result(m, done ? io_raw : 0);
}

void ExecOps::wait_io_lvo(void* ctx, Machine& m) {
    Bus b(m);
    const u32 err = wait_io(of(ctx), b, m.cpu.a[1]);
    if (b.ok()) {
        native::set_result(m, err);
    }
}

void ExecOps::abort_io_lvo(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    const u32 io_raw = m.cpu.a[1];
    if (native::guest_address(m, io_raw) == 0) {
        fault_null(b);
        return;
    }
    const u32 dev = b.r32(io_raw + io_Device);
    if (!b.ok()) {
        return;
    }
    if (native::guest_address(m, dev) == 0) {
        fault_null(b);
        return;
    }
    u32 d0_out = 0;
    if (!call_device_vector(e, b, dev, dev_lvo::AbortIO, 0, 0, io_raw, d0_out)) {
        return;
    }
    native::set_result(m, d0_out);
}

void ExecOps::create_io_request_lvo(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    const u32 port = m.cpu.a[0];
    const u32 size = m.cpu.d[0];
    if (native::guest_address(m, port) == 0 || size < MN_SIZE || size > 0xFFFF) {
        native::set_result(m, 0);
        return;
    }
    const u32 req = e.alloc_mem(size, MEMF_PUBLIC | MEMF_CLEAR);
    if (req == 0) {
        native::set_result(m, 0);
        return;
    }
    b.w8(req + LN_TYPE, NT_REPLYMSG);
    b.w32(req + mn_ReplyPort, port);
    b.w16(req + mn_Length, size);
    if (!b.ok()) {
        e.free_mem(req, size);
        return;
    }
    e.claim_for_program(req, size);
    native::set_result(m, req);
}

void ExecOps::delete_io_request_lvo(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    const u32 io_raw = m.cpu.a[0];
    if (native::guest_address(m, io_raw) == 0) {
        return;
    }
    const u32 len = b.r16(io_raw + mn_Length);
    if (!b.ok() || len == 0) {
        return;
    }
    e.free_mem(io_raw, len);
}

}
