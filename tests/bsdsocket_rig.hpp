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

#include "check.hpp"
#include "exec_rig.hpp"
#include "sockets_rig.hpp"

#include "libs/bsdsocket/bsdsocket.hpp"
#include "libs/bsdsocket/bsdsocket_internal.hpp"
#include "net/bsd_abi.hpp"
#include "net/sockets_internal.hpp"

#include <functional>
#include <initializer_list>
#include <pthread.h>
#include <sanitizer/common_interface_defs.h>
#include <ucontext.h>
#include <utility>
#include <vector>

// A guest machine with exec, lwIP and bsdsocket.library, for the tests of
// the library. A rig starts the stack, makes the library, and opens and
// closes bases through exec's vectors, as a program does.

namespace bsdsocket_rig {

using hombre::i32;
using hombre::u16;
using hombre::u32;
using hombre::u64;
using hombre::u8;
using hombre::usize;
using exec_rig::g_exec;

// The registers of one call into the library, all zero unless a test sets
// them.
struct Args {
    u32 d0 = 0;
    u32 d1 = 0;
    u32 d2 = 0;
    u32 d3 = 0;
    u32 a0 = 0;
    u32 a1 = 0;
    u32 a2 = 0;
    u32 a3 = 0;
};

// The library is too large for a stack and keeps guest addresses between
// rigs, so one stands for the whole process and is made again per rig.
inline hombre::BsdSocket g_library;

// lwIP and the socket core start once in a process.
inline sockets_rig::SocketsRig& stack() {
    static sockets_rig::SocketsRig rig;
    return rig;
}

class BsdRig : public exec_rig::Rig {
public:
    // Where a test keeps its tag lists, its answers and its strings.
    static constexpr u32 kBuf = 0x40000;
    static constexpr u32 kBuf2 = 0x48000;
    static constexpr u32 kText = 0x50000;

    BsdRig() : exec_rig::Rig(exec_rig::kFreeStart, hombre::m68k::CpuModel::M68020) {
        stack();
        CHECK(g_library.init(m, g_exec));
    }

    // OpenLibrary("bsdsocket.library", version) through exec's vector.
    u32 open(u16 version = 4) {
        str(kText, "bsdsocket.library");
        cpu().a[1] = kText;
        cpu().d[0] = version;
        CHECK_EQ(exec(hombre::exec_lvo::OpenLibrary), hombre::m68k::ExitReason::Halt);
        return cpu().d[0];
    }

    // CloseLibrary through exec's vector.
    void close(u32 base) {
        cpu().a[1] = base;
        cpu().d[0] = 0;
        CHECK_EQ(exec(hombre::exec_lvo::CloseLibrary), hombre::m68k::ExitReason::Halt);
    }

    // The library function at offset, called through the vector of base.
    u32 call(u32 base, u32 offset, const Args& args) {
        cpu().d[0] = args.d0;
        cpu().d[1] = args.d1;
        cpu().d[2] = args.d2;
        cpu().d[3] = args.d3;
        cpu().a[0] = args.a0;
        cpu().a[1] = args.a1;
        cpu().a[2] = args.a2;
        cpu().a[3] = args.a3;
        CHECK(exec_rig::Rig::call(base, offset) == hombre::m68k::ExitReason::Halt);
        return cpu().d[0];
    }

    i32 err(u32 base) {
        return static_cast<i32>(call(base, hombre::bsdsocket_lvo::Errno, Args{}));
    }

    // Runs the stack and the library's poll, as the host does.
    void pump(u32 ms) {
        stack().pump(ms);
        g_library.poll();
    }

    hombre::BsdSocket& library() { return g_library; }
};

constexpr u32 kTaskContexts = 64;
constexpr usize kHostStackBytes = 128 * 1024;

// A host context of a task, or of the boot task on the thread's own stack.
struct Context {
    ucontext_t uc{};
    std::vector<u8> stack;
    const void* bottom = nullptr;
    usize bytes = 0;
    void* fake_stack = nullptr;
    void (*entry)(u32) = nullptr;
    u32 arg = 0;
};

thread_local Context* t_starting = nullptr;

void begin_context() {
    __sanitizer_finish_switch_fiber(nullptr, nullptr, nullptr);
    Context& self = *t_starting;
    self.entry(self.arg);
    check::fail(__FILE__, __LINE__, "a context ran to its end");
}

void jump(Context& from, Context& to) {
    t_starting = &to;
    __sanitizer_start_switch_fiber(&from.fake_stack, to.bottom, to.bytes);
    CHECK(swapcontext(&from.uc, &to.uc) == 0);
    __sanitizer_finish_switch_fiber(from.fake_stack, nullptr, nullptr);
}

void make_context(Context& c, void (*entry)(u32), u32 arg) {
    c.stack.assign(kHostStackBytes, 0);
    c.bottom = c.stack.data();
    c.bytes = c.stack.size();
    c.fake_stack = nullptr;
    c.entry = entry;
    c.arg = arg;
    CHECK(getcontext(&c.uc) == 0);
    c.uc.uc_stack.ss_sp = c.stack.data();
    c.uc.uc_stack.ss_size = c.stack.size();
    c.uc.uc_link = nullptr;
    makecontext(&c.uc, begin_context, 0);
}

// The bounds of the calling thread's own stack, for the context that is it.
void use_this_stack(Context& c) {
    pthread_attr_t attr;
    CHECK(pthread_getattr_np(pthread_self(), &attr) == 0);
    void* bottom = nullptr;
    size_t bytes = 0;
    CHECK(pthread_attr_getstack(&attr, &bottom, &bytes) == 0);
    pthread_attr_destroy(&attr);
    c.bottom = bottom;
    c.bytes = bytes;
}

void run_task_context(u32 id) { g_exec.task_main(id); }

// The tasks of a rig, taken in turn on host stacks of their own: one
// processor, the boot task on the thread's stack, and no halts.
class TaskSwitcher {
public:
    TaskSwitcher() { use_this_stack(contexts_[0]); }

    hombre::TaskHost host() {
        hombre::TaskHost h;
        h.create = create;
        h.switch_to = switch_to;
        h.destroy = destroy;
        h.slice_over = slice_over;
        h.poll = poll;
        h.idle = idle;
        h.now_us = now_us;
        h.ctx = this;
        h.kick = kick;
        return h;
    }

private:
    static TaskSwitcher& of(void* ctx) { return *static_cast<TaskSwitcher*>(ctx); }

    static bool create(void* ctx, u32 id) {
        if (id >= kTaskContexts) {
            return false;
        }
        make_context(of(ctx).contexts_[id], run_task_context, id);
        return true;
    }

    static void switch_to(void* ctx, u32 from, u32 to) {
        TaskSwitcher& s = of(ctx);
        CHECK(from < kTaskContexts && to < kTaskContexts);
        s.current_ = to;
        jump(s.contexts_[from], s.contexts_[to]);
    }

    static void destroy(void* ctx, u32 id) {
        TaskSwitcher& s = of(ctx);
        CHECK(id < kTaskContexts && s.current_ != id);
        s.contexts_[id].stack.clear();
    }

    static bool slice_over(void*) { return false; }
    static void poll(void*) {}
    static bool idle(void*) { return false; }
    static u64 now_us(void*) { return 1; }
    static void kick(void*, u32) {}

    Context contexts_[kTaskContexts];
    u32 current_ = 0;
};

u32 new_native_task(exec_rig::Rig& r, const char* name) {
    const u32 task = g_exec.raw_alloc(hombre::ndk::TC_SIZE, hombre::ndk::MEMF_PUBLIC |
                                                               hombre::ndk::MEMF_CLEAR);
    const u32 stack = g_exec.raw_alloc(4096, hombre::ndk::MEMF_PUBLIC |
                                                 hombre::ndk::MEMF_CLEAR);
    const u32 at = g_exec.raw_alloc(32, hombre::ndk::MEMF_PUBLIC);
    CHECK(task != 0 && stack != 0 && at != 0);
    r.put8(task + hombre::ndk::LN_TYPE, hombre::ndk::NT_TASK);
    r.put8(task + hombre::ndk::LN_PRI, 0);
    r.put32(task + hombre::ndk::LN_NAME, r.str(at, name));
    r.put32(task + hombre::ndk::TC_SPLOWER, stack);
    r.put32(task + hombre::ndk::TC_SPUPPER, stack + 4096);
    r.put32(task + hombre::ndk::TC_SPREG, stack + 4096);
    return task;
}

void run_body(void* arg) { (*static_cast<std::function<void()>*>(arg))(); }

// A rig whose boot task runs on the test's thread and whose other tasks wait
// in wait_native, as the tasks of a program do.
class BsdCoresRig : public BsdRig {
public:
    static constexpr u32 kBoot = exec_rig::kData;

    BsdCoresRig() {
        for (u32 i = 0; i < hombre::ndk::TC_SIZE; ++i) {
            put8(kBoot + i, 0);
        }
        put8(kBoot + hombre::ndk::LN_TYPE, hombre::ndk::NT_TASK);
        put32(kBoot + hombre::ndk::TC_SIGALLOC, 0x0000FFFF);
        g_exec.set_task_host(tasks_.host());
        g_exec.set_this_task(kBoot);
    }

    // A native task that runs body, which must outlive the task.
    u32 start(const char* name, std::function<void()>& body) {
        const u32 task = new_native_task(*this, name);
        CHECK_EQ(g_exec.spawn_native(task, run_body, &body, 0, false), task);
        return task;
    }

private:
    TaskSwitcher tasks_;
};

}
