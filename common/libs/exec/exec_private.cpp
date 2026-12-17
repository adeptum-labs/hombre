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

using m68k::Machine;

namespace {

// struct PrivateInfo: pi_Size, then eight ULONGs.
constexpr u32 kInfoBytes = 36;

}  // namespace

// Whose private memory a task uses: its program's; for a task that runs no
// program, its own; for code that runs in no task, the machine's.
u64 Exec::private_key(i32 slot) const {
    if (slot < 0) {
        return u64{1} << 33;
    }
    const u32 program = tasks_[static_cast<u32>(slot)].program;
    return program != 0 ? program : (u64{1} << 32 | static_cast<u32>(slot));
}

// Shows the window of the task in slot on this processor and lets its
// translated code reach it; for any other task, keeps its code to guest
// memory.
void Exec::private_enter(i32 slot) {
    if (m_ == nullptr || m_->jit == nullptr) {
        return;
    }
    m_->jit->set_reach_limit(private_.spaces() != 0 ? private_.enter(private_key(slot)) : 0);
}

void Exec::set_private_host(const PrivateHost& host, u32 limit_units) {
    private_.end_all();
    private_.reset(host, limit_units);
    if (m_ != nullptr) {
        m_->reach = private_.enabled() ? m68k::PrivateReach{&Exec::reach_private, this}
                                       : m68k::PrivateReach{};
        if (m_->jit != nullptr) {
            m_->jit->set_reach_limit(0);
        }
    }
}

u8* Exec::reach_private(void* ctx, u32 addr, u32 bytes) {
    Exec& e = *static_cast<Exec*>(ctx);
    const u64 key = e.private_key(e.sched_.current());
    if (!e.private_.reaches(key, addr, bytes)) {
        return nullptr;
    }
    // This processor may still show another program's window: a task of the
    // program may have got its first memory on another processor.
    (void)e.private_.enter(key);
    return e.m_->mem.base + addr;
}

// The calling task's key; false when it may have no private memory: none
// on this machine, or one of exec's interrupt tasks, which run for every
// program.
bool Exec::private_caller(u64& key) const {
    if (!private_.enabled() || (task_ != 0 && (task_ == vertb_task_ || task_ == interrupt_task_))) {
        return false;
    }
    key = private_key(sched_.current());
    return true;
}

HighFigures Exec::high_figures() const {
    HighFigures f;
    if (high_source_.read != nullptr) {
        high_source_.read(high_source_.ctx, f);
    }
    f.private_memory = u64{private_.units_held()} * kPrivateUnit;
    return f;
}

bool Exec::private_figures(PrivateFigures& out) const {
    u64 key = 0;
    if (!private_caller(key)) {
        return false;
    }
    out = private_.figures(key);
    return true;
}

void ExecOps::alloc_private(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    u64 key = 0;
    u32 address = 0;
    if (e.private_caller(key)) {
        address = e.private_.alloc(key, m.cpu.d[0], m.cpu.d[1]);
        e.private_enter(e.sched_.current());
    }
    native::set_result(m, address);
}

void ExecOps::free_private(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    u64 key = 0;
    const u32 address = native::guest_address(m, m.cpu.a[1]);
    if (address != 0 && e.private_caller(key)) {
        e.private_.free(key, address);
        e.private_enter(e.sched_.current());
    }
}

void ExecOps::create_private_store(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    u64 key = 0;
    u32 handle = 0;
    if (e.private_caller(key)) {
        handle = e.private_.create_store(key, m.cpu.d[0], m.cpu.d[1]);
        e.private_enter(e.sched_.current());
    }
    native::set_result(m, handle);
}

void ExecOps::delete_private_store(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    u64 key = 0;
    if (e.private_caller(key)) {
        e.private_.delete_store(key, m.cpu.a[0]);
    }
}

void ExecOps::map_private(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    u64 key = 0;
    u32 address = 0;
    if (e.private_caller(key)) {
        address = e.private_.map(key, m.cpu.a[0], m.cpu.d[0], m.cpu.d[1],
                                 native::guest_address(m, m.cpu.a[1]));
    }
    native::set_result(m, address);
}

void ExecOps::unmap_private(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    u64 key = 0;
    if (e.private_caller(key)) {
        (void)e.private_.unmap(key, native::guest_address(m, m.cpu.a[1]), m.cpu.d[0]);
    }
}

// Fills the longs after pi_Size that fit in pi_Size bytes; 0 for a
// machine without private memory.
void ExecOps::private_info(void* ctx, Machine& m) {
    Exec& e = of(ctx);
    Bus b(m);
    b.allow_private();
    const u32 info = m.cpu.a[0];
    u64 key = 0;
    if (!e.private_caller(key)) {
        native::set_result(m, 0);
        return;
    }
    const u32 room = b.r32(info);
    if (!b.ok()) {
        return;
    }
    const u32 bytes = room < kInfoBytes ? room & ~3u : kInfoBytes;
    const PrivateFigures f = e.private_.figures(key);
    const u32 values[8] = {kPrivateUnit,       kPrivateWindowStart, f.window_units,
                           f.free_window_units, f.largest_free_run,  f.pool_units,
                           f.program_units,     f.program_limit};
    for (u32 at = 4; at < bytes; at += 4) {
        b.w32(info + at, values[at / 4 - 1]);
    }
    if (b.ok()) {
        native::set_result(m, bytes < 4 ? 0 : bytes);
    }
}

bool ExecOps::private_buffer(Exec& e, Bus& b, u32 io) {
    if (!e.private_.enabled() || b.r16(io + mn_Length) < IOSTD_SIZE) {
        return false;
    }
    const u32 data = b.r32(io + io_Data);
    return b.ok() && in_private_window(native::guest_address(b.machine(), data));
}

}
