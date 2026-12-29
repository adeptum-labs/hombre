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

// The locks of the system's libraries between tasks: each lock keeps a second
// task out until it is given back, Hombre's own drawing and list changes take
// the same locks, and nothing waits for a task that is gone. The tasks are
// real ones, each on a host stack of its own, on one processor.
//
// An argument runs the tests whose names contain it, none runs them all.

#include "all_libs_rig.hpp"
#include "hid_mouse.hpp"
#include "libs/display_modes.hpp"
#include "shell/shell_window.hpp"

#include <algorithm>
#include <cstring>
#include <functional>
#include <memory>
#include <pthread.h>
#include <sanitizer/common_interface_defs.h>
#include <ucontext.h>

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace exec_rig;

namespace {

// --- tasks on host stacks ------------------------------------------------

constexpr usize kHostStackBytes = 256 * 1024;
constexpr u32 kGuestStack = 4096;
constexpr u32 kGo = 1u << 20;  // the signal a task that holds a lock waits for

struct Context {
    ucontext_t uc{};
    std::vector<u8> stack;  // none for the test's own stack
    const void* bottom = nullptr;
    usize bytes = 0;
    void* fake_stack = nullptr;
    u32 id = 0;
};

Context* g_starting = nullptr;

void begin_context() {
    __sanitizer_finish_switch_fiber(nullptr, nullptr, nullptr);
    g_exec.task_main(g_starting->id);
    check::fail(__FILE__, __LINE__, "a task context ran to its end");
}

class Tasks {
public:
    Tasks() {
        pthread_attr_t attr;
        CHECK(pthread_getattr_np(pthread_self(), &attr) == 0);
        void* bottom = nullptr;
        size_t bytes = 0;
        CHECK(pthread_attr_getstack(&attr, &bottom, &bytes) == 0);
        pthread_attr_destroy(&attr);
        contexts_[0].bottom = bottom;
        contexts_[0].bytes = bytes;
    }

    TaskHost host() {
        return TaskHost{create, switch_to, destroy, slice_over, nullptr, idle, now, this};
    }

    // A task of priority pri that runs body once the test lets it run.
    u32 spawn(std::function<void()> body, i8 pri = 1) {
        const u32 task =
            g_exec.raw_alloc(TC_SIZE + 16 + kGuestStack, MEMF_PUBLIC | MEMF_CLEAR);
        CHECK(task != 0);
        const u32 name = task + TC_SIZE;
        const u32 low = name + 16;
        for (u32 i = 0; i < 6; ++i) {
            put8(name + i, static_cast<u8>("locker"[i]));
        }
        put8(task + LN_TYPE, NT_TASK);
        put32(task + LN_NAME, name);
        put32(task + TC_SIGALLOC, 0x0000FFFF);
        put32(task + TC_SPLOWER, low);
        put32(task + TC_SPUPPER, low + kGuestStack);
        put32(task + TC_SPREG, low + kGuestStack);
        bodies_.push_back(std::make_unique<std::function<void()>>(std::move(body)));
        CHECK_EQ(g_exec.spawn_native(task, run_body, bodies_.back().get(), pri, true), task);
        return task;
    }

    // Whether the task waits, as one blocked on a lock does.
    static bool waiting(u32 task) {
        const i32 slot = g_exec.scheduler().find(task);
        return slot >= 0 &&
               g_exec.scheduler().slot(static_cast<u32>(slot)).state == TaskState::Waiting;
    }

    bool stuck() const { return stuck_; }

private:
    static void put8(u32 at, u32 v) {
        native::Bus b(*machine);
        b.w8(at, v);
        CHECK(b.ok());
    }
    static void put32(u32 at, u32 v) {
        native::Bus b(*machine);
        b.w32(at, v);
        CHECK(b.ok());
    }

    static void run_body(void* arg) { (*static_cast<std::function<void()>*>(arg))(); }

    static void jump(Context& from, Context& to) {
        g_starting = &to;
        __sanitizer_start_switch_fiber(&from.fake_stack, to.bottom, to.bytes);
        CHECK(swapcontext(&from.uc, &to.uc) == 0);
        __sanitizer_finish_switch_fiber(from.fake_stack, nullptr, nullptr);
    }

    static Tasks& of(void* ctx) { return *static_cast<Tasks*>(ctx); }

    static bool create(void* ctx, u32 id) {
        CHECK(id < kContexts);
        Context& c = of(ctx).contexts_[id];
        c.stack.assign(kHostStackBytes, 0);
        c.bottom = c.stack.data();
        c.bytes = c.stack.size();
        c.fake_stack = nullptr;
        c.id = id;
        CHECK(getcontext(&c.uc) == 0);
        c.uc.uc_stack.ss_sp = c.stack.data();
        c.uc.uc_stack.ss_size = c.stack.size();
        c.uc.uc_link = nullptr;
        makecontext(&c.uc, begin_context, 0);
        return true;
    }

    static void switch_to(void* ctx, u32 from, u32 to) {
        jump(of(ctx).contexts_[from], of(ctx).contexts_[to]);
    }

    static void destroy(void* ctx, u32 id) { of(ctx).contexts_[id].stack = std::vector<u8>(); }

    static bool slice_over(void*) { return false; }

    // Nothing wakes a task from outside: all of them waiting is a deadlock.
    // A task that sleeps until a signal, as Intuition's does, keeps exec
    // idling for good then, which ends the test.
    static bool idle(void* ctx) {
        Tasks& t = of(ctx);
        t.stuck_ = true;
        CHECK(++t.idles_ < 100);
        return false;
    }

    // The clock stands still: no timed wait ever runs out.
    static u64 now(void*) { return 1000; }

    // By task slot: more than any test here makes.
    static constexpr u32 kContexts = 64;
    Context contexts_[kContexts];
    std::vector<std::unique_ptr<std::function<void()>>> bodies_;
    bool stuck_ = false;
    u32 idles_ = 0;

public:
    static inline Machine* machine = nullptr;
};

// --- the scene -------------------------------------------------------------

constexpr u32 kNewScreen = kData;
constexpr u32 kNewWindow = kData + 0x100;
constexpr u32 kText = kData + 0x200;
constexpr u32 kTags = kData + 0x300;
constexpr u32 kMenu = kData + 0x400;
constexpr u32 kValues = kData + 0x500;

struct Regs {
    Reg reg;
    u32 value;
};

// Calls the vector of a library, as a program's code calls it, in the running
// task.
u32 call(u32 base, u32 lvo, std::initializer_list<Regs> regs = {}) {
    LibraryCall args;
    for (const Regs& r : regs) {
        const u32 n = static_cast<u32>(r.reg);
        if (n < 8) {
            args.d[n] = r.value;
        } else {
            args.a[n - 8] = r.value;
        }
    }
    u32 d0 = 0;
    CHECK(g_exec.call_library(base, lvo, args, d0));
    return d0;
}

u32 gfx() { return g_graphics.graphics_base(); }
u32 intui() { return g_intuition.intuition_base(); }
u32 layers() { return g_layers.base(); }
u32 doslib() { return g_dos.dos_base(); }
u32 cgx() { return g_cybergraphics.base(); }
u32 execlib() { return g_exec.exec_base(); }

void wait_go() { call(execlib(), exec_lvo::Wait, {{Reg::D0, kGo}}); }

struct Scene {
    Rig r;
    Tasks tasks;
    u32 screen = 0;
    u32 first = 0;
    u32 second = 0;

    explicit Scene(bool windows = true) {
        Tasks::machine = &r.m;
        make_every_library(r);
        g_layers.set_graphics(g_graphics);
        g_exec.set_task_host(tasks.host());
        r.put16(kNewScreen + ns_Width, 320);
        r.put16(kNewScreen + ns_Height, 200);
        r.put16(kNewScreen + ns_Depth, 2);
        r.put16(kNewScreen + ns_Type, CUSTOMSCREEN);
        r.put32(kNewScreen + ns_DefaultTitle, r.str(kText, "Locks"));
        screen = g_intuition.open_screen(kNewScreen, 0);
        CHECK(screen != 0);
        g_intuition.set_default_screen(screen);
        if (windows) {
            first = open_window(screen, 10, 20);
            second = open_window(screen, 150, 40);
        }
    }

    ~Scene() {
        CHECK(!tasks.stuck());
        CHECK_EQ(r.m.cpu.exit, ExitReason::None);
    }

    u32 open_window(u32 on, i32 left, i32 top, u32 flags = WFLG_DRAGBAR | WFLG_DEPTHGADGET) {
        for (u32 i = 0; i < NewWindow_SIZEOF; ++i) {
            r.put8(kNewWindow + i, 0);
        }
        r.put16(kNewWindow + nw_LeftEdge, static_cast<u32>(left));
        r.put16(kNewWindow + nw_TopEdge, static_cast<u32>(top));
        r.put16(kNewWindow + nw_Width, 100);
        r.put16(kNewWindow + nw_Height, 60);
        r.put32(kNewWindow + nw_Flags, flags);
        r.put32(kNewWindow + nw_Screen, on);
        r.put16(kNewWindow + nw_Type, CUSTOMSCREEN);
        const u32 window = g_intuition.open_window(kNewWindow, 0);
        CHECK(window != 0);
        return window;
    }

    u32 rp(u32 window) const { return r.get32(window + wd_RPort); }
    u32 layer(u32 window) const { return r.get32(rp(window) + rp_Layer); }
    u32 left(u32 window) const { return r.get16(window + wd_LeftEdge); }
    u32 layer_info() const { return screen + sc_LayerInfo; }

    bool listed(u32 window) const {
        for (u32 w = r.get32(screen + sc_FirstWindow); w != 0; w = r.get32(w + wd_NextWindow)) {
            if (w == window) {
                return true;
            }
        }
        return false;
    }

    // The bytes of the planes, or the pixels, of the bitmap.
    std::vector<u8> bytes(u32 bitmap) const {
        const u32 row = r.get16(bitmap + bm_BytesPerRow);
        const u32 rows = r.get16(bitmap + bm_Rows);
        const u32 planes = g_graphics.deep(bitmap) != nullptr ? 1 : r.get8(bitmap + bm_Depth);
        std::vector<u8> out;
        for (u32 p = 0; p < planes; ++p) {
            const u32 at = r.get32(bitmap + bm_Planes + p * 4);
            for (u32 i = 0; i < row * rows; ++i) {
                out.push_back(static_cast<u8>(r.get8(at + i)));
            }
        }
        return out;
    }
    std::vector<u8> pixels(u32 window) const { return bytes(r.get32(rp(window) + rp_BitMap)); }

    bool run(u32 task) { return g_exec.let_run(task); }
    void go(u32 task) {
        g_exec.signal_task(task, kGo);
        CHECK(run(task));
    }
};

void fill(u32 rp, u32 pen, i32 x0 = 20, i32 y0 = 20, i32 x1 = 40, i32 y1 = 30) {
    call(gfx(), graphics_lvo::SetAPen, {{Reg::A1, rp}, {Reg::D0, pen}});
    call(gfx(), graphics_lvo::RectFill,
         {{Reg::A1, rp},
          {Reg::D0, static_cast<u32>(x0)},
          {Reg::D1, static_cast<u32>(y0)},
          {Reg::D2, static_cast<u32>(x1)},
          {Reg::D3, static_cast<u32>(y1)}});
}

void lock_rom(u32 layer) { call(gfx(), graphics_lvo::LockLayerRom, {{Reg::A5, layer}}); }
void unlock_rom(u32 layer) { call(gfx(), graphics_lvo::UnlockLayerRom, {{Reg::A5, layer}}); }
u32 attempt_rom(u32 layer) {
    return call(gfx(), graphics_lvo::AttemptLockLayerRom, {{Reg::A5, layer}});
}

// Whether the layer is free for another task: that task tries it.
bool free_for_others(Scene& s, u32 layer) {
    u32 got = 2;
    const u32 task = s.tasks.spawn([&got, layer] {
        got = attempt_rom(layer);
        if (got != 0) {
            unlock_rom(layer);
        }
    });
    CHECK(s.run(task));
    CHECK(got != 2);
    return got != 0;
}

// --- layer locks ---------------------------------------------------------

void a_second_lock_layer_rom_waits() {
    Scene s;
    const u32 layer = s.layer(s.first);
    lock_rom(layer);
    bool got = false;
    const u32 other = s.tasks.spawn([&] {
        lock_rom(layer);
        got = true;
        unlock_rom(layer);
    });
    CHECK(s.run(other));
    CHECK(!got);
    CHECK(Tasks::waiting(other));
    unlock_rom(layer);
    CHECK(s.run(other));
    CHECK(got);
}

void attempt_lock_layer_rom_fails_while_another_holds_it() {
    Scene s;
    const u32 layer = s.layer(s.first);
    lock_rom(layer);
    CHECK(!free_for_others(s, layer));
    CHECK_EQ(attempt_rom(layer), 1u);  // the holder nests
    unlock_rom(layer);
    CHECK(!free_for_others(s, layer));
    unlock_rom(layer);
    CHECK(free_for_others(s, layer));
}

void lock_layer_and_lock_layer_rom_are_one_lock() {
    Scene s;
    const u32 layer = s.layer(s.first);
    call(layers(), layers_lvo::LockLayer, {{Reg::A1, layer}});
    bool got = false;
    const u32 other = s.tasks.spawn([&] {
        lock_rom(layer);
        got = true;
        unlock_rom(layer);
    });
    CHECK(s.run(other));
    CHECK(!got);
    call(layers(), layers_lvo::UnlockLayer, {{Reg::A0, layer}});
    CHECK(s.run(other));
    CHECK(got);
}

void unlocking_a_layer_another_holds_changes_nothing() {
    Scene s;
    const u32 layer = s.layer(s.first);
    lock_rom(layer);
    const u32 other = s.tasks.spawn([&] { unlock_rom(layer); });
    CHECK(s.run(other));
    CHECK(!free_for_others(s, layer));
    unlock_rom(layer);
    CHECK(free_for_others(s, layer));
}

void drawing_into_a_locked_layer_waits() {
    Scene s;
    const u32 rp = s.rp(s.first);
    const u32 layer = s.layer(s.first);
    s.r.str(kText, "lock");
    const u32 source = g_graphics.alloc_deep_bitmap(8, 8, PixFmt::Lut8);
    CHECK(source != 0);
    const std::function<void()> draws[] = {
        [&] { fill(rp, 3); },
        [&] {
            call(gfx(), graphics_lvo::SetAPen, {{Reg::A1, rp}, {Reg::D0, 2}});
            call(gfx(), graphics_lvo::Move, {{Reg::A1, rp}, {Reg::D0, 10}, {Reg::D1, 40}});
            call(gfx(), graphics_lvo::Draw, {{Reg::A1, rp}, {Reg::D0, 60}, {Reg::D1, 45}});
        },
        [&] {
            call(gfx(), graphics_lvo::SetAPen, {{Reg::A1, rp}, {Reg::D0, 1}});
            call(gfx(), graphics_lvo::Move, {{Reg::A1, rp}, {Reg::D0, 10}, {Reg::D1, 30}});
            call(gfx(), graphics_lvo::Text, {{Reg::A1, rp}, {Reg::A0, kText}, {Reg::D0, 4}});
        },
        [&] { call(gfx(), graphics_lvo::SetRast, {{Reg::A1, rp}, {Reg::D0, 2}}); },
        [&] {
            call(gfx(), graphics_lvo::BltBitMapRastPort,
                 {{Reg::A0, source},
                  {Reg::A1, rp},
                  {Reg::D2, 50},
                  {Reg::D3, 20},
                  {Reg::D4, 8},
                  {Reg::D5, 8},
                  {Reg::D6, 0x30}});
        },
        [&] {
            call(gfx(), graphics_lvo::SetAPen, {{Reg::A1, rp}, {Reg::D0, 3}});
            call(gfx(), graphics_lvo::WritePixel, {{Reg::A1, rp}, {Reg::D0, 70}, {Reg::D1, 25}});
        },
        [&] {
            call(gfx(), graphics_lvo::EraseRect,
                 {{Reg::A1, rp}, {Reg::D0, 0}, {Reg::D1, 0}, {Reg::D2, 99}, {Reg::D3, 59}});
        },
        [&] {
            call(gfx(), graphics_lvo::ScrollRaster,
                 {{Reg::A1, rp},
                  {Reg::D1, 3},
                  {Reg::D2, 5},
                  {Reg::D3, 12},
                  {Reg::D4, 90},
                  {Reg::D5, 50}});
        },
        [&] { g_intuition.refresh_window_frame(s.first); },
    };
    for (const std::function<void()>& draw : draws) {
        fill(rp, 1, 5, 14, 95, 55);
        lock_rom(layer);
        const std::vector<u8> before = s.pixels(s.first);
        bool done = false;
        const u32 other = s.tasks.spawn([&] {
            draw();
            done = true;
        });
        CHECK(s.run(other));
        CHECK(!done);
        CHECK(s.pixels(s.first) == before);
        unlock_rom(layer);
        CHECK(s.run(other));
        CHECK(done);
    }
}

void the_holder_draws_into_its_layer() {
    Scene s;
    const u32 rp = s.rp(s.first);
    lock_rom(s.layer(s.first));
    const std::vector<u8> before = s.pixels(s.first);
    fill(rp, 3);
    CHECK(s.pixels(s.first) != before);
    unlock_rom(s.layer(s.first));
}

void other_layers_stay_open_to_drawing() {
    Scene s;
    lock_rom(s.layer(s.first));
    const std::vector<u8> before = s.pixels(s.second);
    bool done = false;
    const u32 other = s.tasks.spawn([&] {
        fill(s.rp(s.second), 3);
        done = true;
    });
    CHECK(s.run(other));
    CHECK(done);
    CHECK(s.pixels(s.second) != before);
    unlock_rom(s.layer(s.first));
}

void lock_layer_info_keeps_a_second_one_out() {
    Scene s;
    call(layers(), layers_lvo::LockLayerInfo, {{Reg::A0, s.layer_info()}});
    bool got = false;
    const u32 other = s.tasks.spawn([&] {
        call(layers(), layers_lvo::LockLayerInfo, {{Reg::A0, s.layer_info()}});
        got = true;
        call(layers(), layers_lvo::UnlockLayerInfo, {{Reg::A0, s.layer_info()}});
    });
    CHECK(s.run(other));
    CHECK(!got);
    call(layers(), layers_lvo::UnlockLayerInfo, {{Reg::A0, s.layer_info()}});
    CHECK(s.run(other));
    CHECK(got);
}

void lock_layers_holds_the_layer_info_and_every_layer() {
    Scene s;
    call(layers(), layers_lvo::LockLayers, {{Reg::A0, s.layer_info()}});
    CHECK(!free_for_others(s, s.layer(s.first)));
    CHECK(!free_for_others(s, s.layer(s.second)));
    bool got = false;
    const u32 other = s.tasks.spawn([&] {
        call(layers(), layers_lvo::LockLayerInfo, {{Reg::A0, s.layer_info()}});
        got = true;
        call(layers(), layers_lvo::UnlockLayerInfo, {{Reg::A0, s.layer_info()}});
    });
    CHECK(s.run(other));
    CHECK(!got);
    call(layers(), layers_lvo::UnlockLayers, {{Reg::A0, s.layer_info()}});
    CHECK(free_for_others(s, s.layer(s.first)));
    CHECK(free_for_others(s, s.layer(s.second)));
    // The waiter, woken, may have run behind those tries already.
    (void)s.run(other);
    CHECK(got);
}

// What a task that waits for all the layers has of them goes to a holder that
// blocks on it, so one that holds a layer and then takes the Layer_Info and
// another goes on.
void lock_layers_waits_without_deadlocking_a_holder() {
    Scene s;
    lock_rom(s.layer(s.second));
    bool got = false;
    const u32 other = s.tasks.spawn([&] {
        call(layers(), layers_lvo::LockLayers, {{Reg::A0, s.layer_info()}});
        got = true;
        call(layers(), layers_lvo::UnlockLayers, {{Reg::A0, s.layer_info()}});
    });
    CHECK(s.run(other));
    CHECK(!got);
    call(layers(), layers_lvo::LockLayerInfo, {{Reg::A0, s.layer_info()}});
    lock_rom(s.layer(s.first));
    unlock_rom(s.layer(s.first));
    call(layers(), layers_lvo::UnlockLayerInfo, {{Reg::A0, s.layer_info()}});
    unlock_rom(s.layer(s.second));
    CHECK(s.run(other));
    CHECK(got);
}

// A program's own layer over a bitmap of its own.
struct MadeLayer {
    u32 info = 0;
    u32 bitmap = 0;
    u32 layer = 0;
    u32 rp = 0;
};

u32 add_layer(const MadeLayer& made) {
    return call(layers(), layers_lvo::CreateUpfrontLayer,
                {{Reg::A0, made.info},
                 {Reg::A1, made.bitmap},
                 {Reg::D2, 7},
                 {Reg::D3, 7},
                 {Reg::D4, LAYERSIMPLE}});
}

MadeLayer make_layer(Scene& s) {
    MadeLayer made;
    made.info = call(layers(), layers_lvo::NewLayerInfo);
    made.bitmap = call(gfx(), graphics_lvo::AllocBitMap,
                       {{Reg::D0, 64}, {Reg::D1, 32}, {Reg::D2, 2}, {Reg::D3, 2}});
    CHECK(made.info != 0 && made.bitmap != 0);
    made.layer = call(layers(), layers_lvo::CreateUpfrontLayer,
                      {{Reg::A0, made.info},
                       {Reg::A1, made.bitmap},
                       {Reg::D0, 0},
                       {Reg::D1, 0},
                       {Reg::D2, 31},
                       {Reg::D3, 31},
                       {Reg::D4, LAYERSIMPLE}});
    CHECK(made.layer != 0);
    made.rp = s.r.get32(made.layer + ly_rp);
    return made;
}

void a_made_layer_locks_as_a_window_does() {
    Scene s;
    const MadeLayer made = make_layer(s);
    lock_rom(made.layer);
    const std::vector<u8> before = s.bytes(made.bitmap);
    bool done = false;
    const u32 other = s.tasks.spawn([&] {
        fill(made.rp, 3, 0, 0, 15, 15);
        done = true;
    });
    CHECK(s.run(other));
    CHECK(!done);
    CHECK(s.bytes(made.bitmap) == before);
    unlock_rom(made.layer);
    CHECK(s.run(other));
    CHECK(done);
    CHECK(s.bytes(made.bitmap) != before);
    call(layers(), layers_lvo::DeleteLayer, {{Reg::A1, made.layer}});
    call(layers(), layers_lvo::DisposeLayerInfo, {{Reg::A0, made.info}});
}

void making_a_layer_waits_for_the_layer_info() {
    Scene s;
    const MadeLayer made = make_layer(s);
    call(layers(), layers_lvo::LockLayerInfo, {{Reg::A0, made.info}});
    u32 second = 0;
    const u32 other = s.tasks.spawn([&] { second = add_layer(made); });
    CHECK(s.run(other));
    CHECK_EQ(second, 0u);
    call(layers(), layers_lvo::UnlockLayerInfo, {{Reg::A0, made.info}});
    CHECK(s.run(other));
    CHECK(second != 0);
}

void lock_layers_goes_on_without_a_layer_deleted_meanwhile() {
    Scene s;
    const MadeLayer made = make_layer(s);
    const u32 going = add_layer(made);
    CHECK(going != 0);
    lock_rom(going);
    bool held = false;
    const u32 other = s.tasks.spawn([&] {
        call(layers(), layers_lvo::LockLayers, {{Reg::A0, made.info}});
        held = g_exec.holds_semaphore(made.layer + ly_Lock) &&
               g_exec.holds_semaphore(made.info + li_Lock);
        call(layers(), layers_lvo::UnlockLayers, {{Reg::A0, made.info}});
    });
    CHECK(s.run(other));
    CHECK(Tasks::waiting(other));
    CHECK_EQ(call(layers(), layers_lvo::DeleteLayer, {{Reg::A1, going}}), 1u);
    (void)s.run(other);
    CHECK(held);
}

void deleting_a_layer_lets_its_waiters_go() {
    Scene s;
    const MadeLayer made = make_layer(s);
    lock_rom(made.layer);
    const std::vector<u8> before = s.bytes(made.bitmap);
    bool done = false;
    const u32 other = s.tasks.spawn([&] {
        fill(made.rp, 3, 0, 0, 15, 15);
        done = true;
    });
    CHECK(s.run(other));
    CHECK(!done);
    CHECK_EQ(call(layers(), layers_lvo::DeleteLayer, {{Reg::A1, made.layer}}), 1u);
    CHECK(s.run(other));
    CHECK(done);
    CHECK(s.bytes(made.bitmap) == before);
}

void unlocking_a_deleted_layer_writes_nothing() {
    Scene s;
    const MadeLayer made = make_layer(s);
    const u32 task = s.tasks.spawn([&] {
        lock_rom(made.layer);
        call(layers(), layers_lvo::DeleteLayer, {{Reg::A1, made.layer}});
        const u32 lock = made.layer + ly_Lock;
        const auto state = [&] {
            return std::vector<u32>{s.r.get16(lock + SS_NESTCOUNT), s.r.get32(lock + SS_OWNER),
                                    s.r.get16(lock + SS_QUEUECOUNT)};
        };
        const std::vector<u32> before = state();
        unlock_rom(made.layer);
        CHECK(state() == before);
    });
    CHECK(s.run(task));
}

void install_clip_region_waits_for_the_layer() {
    Scene s;
    const u32 layer = s.layer(s.first);
    lock_rom(layer);
    const u32 other = s.tasks.spawn([&] {
        call(layers(), layers_lvo::InstallClipRegion,
             {{Reg::A0, layer}, {Reg::A1, kValues}});
    });
    CHECK(s.run(other));
    CHECK_EQ(s.r.get32(layer + ly_ClipRegion), 0u);
    unlock_rom(layer);
    CHECK(s.run(other));
    CHECK_EQ(s.r.get32(layer + ly_ClipRegion), kValues);
}

// --- tasks that go away ----------------------------------------------------

void a_removed_task_lets_go_of_its_locks() {
    Scene s;
    const u32 layer = s.layer(s.first);
    const u32 other = s.tasks.spawn([&] {
        lock_rom(layer);
        lock_rom(layer);
        call(layers(), layers_lvo::LockLayerInfo, {{Reg::A0, s.layer_info()}});
        call(intui(), intuition_lvo::LockIBase);
        call(doslib(), dos_lvo::LockDosList, {{Reg::D1, LDF_READ | LDF_ASSIGNS}});
        wait_go();
    });
    CHECK(s.run(other));
    CHECK(!free_for_others(s, layer));
    call(execlib(), exec_lvo::RemTask, {{Reg::A1, other}});
    CHECK(free_for_others(s, layer));
    call(layers(), layers_lvo::LockLayerInfo, {{Reg::A0, s.layer_info()}});
    call(intui(), intuition_lvo::LockIBase);
    CHECK(call(doslib(), dos_lvo::AttemptLockDosList,
               {{Reg::D1, LDF_WRITE | LDF_ASSIGNS}}) != 0);
}

void a_task_that_ends_lets_go_of_its_layer() {
    Scene s;
    const u32 layer = s.layer(s.first);
    const u32 other = s.tasks.spawn([&] {
        lock_rom(layer);
        wait_go();
    });
    CHECK(s.run(other));
    CHECK(!free_for_others(s, layer));
    s.go(other);
    CHECK(g_exec.scheduler().find(other) < 0);
    CHECK(free_for_others(s, layer));
}

void a_waiter_behind_a_removed_holder_goes_on() {
    Scene s;
    const u32 layer = s.layer(s.first);
    const u32 holder = s.tasks.spawn([&] {
        lock_rom(layer);
        wait_go();
    });
    CHECK(s.run(holder));
    bool done = false;
    const u32 waiter = s.tasks.spawn([&] {
        fill(s.rp(s.first), 3);
        done = true;
    });
    CHECK(s.run(waiter));
    CHECK(!done);
    call(execlib(), exec_lvo::RemTask, {{Reg::A1, holder}});
    CHECK(s.run(waiter));
    CHECK(done);
}

void a_program_that_ends_lets_go_of_what_it_still_holds() {
    Scene s;
    const u32 layer = s.layer(s.first);
    const u32 other = s.tasks.spawn([&] {
        const u32 task = g_exec.this_task();
        CHECK(g_exec.begin_program(task, 0x100, true) != 0);
        lock_rom(layer);
        wait_go();
        g_exec.end_program(task);
        wait_go();
    });
    CHECK(s.run(other));
    CHECK(!free_for_others(s, layer));
    s.go(other);
    CHECK(free_for_others(s, layer));
    s.go(other);
}

// --- Intuition ---------------------------------------------------------------

void lock_ibase_keeps_a_second_one_out() {
    Scene s;
    call(intui(), intuition_lvo::LockIBase);
    bool got = false;
    const u32 other = s.tasks.spawn([&] {
        call(intui(), intuition_lvo::LockIBase);
        got = true;
        call(intui(), intuition_lvo::UnlockIBase);
    });
    CHECK(s.run(other));
    CHECK(!got);
    call(intui(), intuition_lvo::UnlockIBase);
    CHECK(s.run(other));
    CHECK(got);
}

void window_changes_wait_for_lock_ibase() {
    Scene s;
    call(intui(), intuition_lvo::LockIBase);
    const u32 other = s.tasks.spawn([&] {
        call(intui(), intuition_lvo::MoveWindow,
             {{Reg::A0, s.second}, {Reg::D0, 10}, {Reg::D1, 0}});
    });
    CHECK(s.run(other));
    CHECK_EQ(s.left(s.second), 150u);
    CHECK(g_exec.scheduler().find(other) < 0);  // the caller went on
    call(intui(), intuition_lvo::UnlockIBase);
    g_intuition.run_input();
    CHECK_EQ(s.left(s.second), 160u);
}

void input_waits_for_lock_ibase() {
    Scene s;
    CHECK(g_intuition.start_input_task());
    const u32 other = s.tasks.spawn([&] {
        call(intui(), intuition_lvo::LockIBase);
        wait_go();
        call(intui(), intuition_lvo::UnlockIBase);
    });
    CHECK(s.run(other));
    g_intuition.pointer_event(200, 100, 0, 0, 0, true);
    CHECK(s.run(g_intuition.input_task()));
    CHECK(s.r.get16(s.screen + sc_MouseX) != 200u);
    s.go(other);
    // The input task, woken first, may have run already.
    (void)s.run(g_intuition.input_task());
    CHECK_EQ(s.r.get16(s.screen + sc_MouseX), 200u);
}

// A press waits for the window's layer and hits what is there once it has it.
void a_press_on_a_locked_window_hits_what_is_there_afterwards() {
    Scene s;
    const u32 gadget = kData + 0x700;
    s.r.put16(gadget + gg_LeftEdge, 20);
    s.r.put16(gadget + gg_TopEdge, 20);
    s.r.put16(gadget + gg_Width, 20);
    s.r.put16(gadget + gg_Height, 10);
    s.r.put16(gadget + gg_Activation, GACT_RELVERIFY);
    s.r.put16(gadget + gg_GadgetType, GTYP_BOOLGADGET);
    call(intui(), intuition_lvo::AddGadget, {{Reg::A0, s.first}, {Reg::A1, gadget}});
    call(intui(), intuition_lvo::ActivateWindow, {{Reg::A0, s.first}});
    CHECK(g_intuition.start_input_task());
    const u32 holder = s.tasks.spawn([&] {
        lock_rom(s.layer(s.first));
        wait_go();
        s.r.put16(gadget + gg_LeftEdge, 60);
        unlock_rom(s.layer(s.first));
    });
    CHECK(s.run(holder));
    const auto selected = [&] {
        return (s.r.get16(gadget + gg_Flags) & GFLG_SELECTED) != 0;
    };
    g_intuition.pointer_event(35, 45, kMouseLeft, kMouseLeft, 0, false);
    CHECK(s.run(g_intuition.input_task()));
    CHECK(Tasks::waiting(g_intuition.input_task()));
    CHECK(!selected());
    s.go(holder);
    (void)s.run(g_intuition.input_task());
    CHECK(!selected());
    g_intuition.pointer_event(35, 45, 0, 0, kMouseLeft, false);
    g_intuition.pointer_event(75, 45, kMouseLeft, kMouseLeft, 0, false);
    (void)s.run(g_intuition.input_task());
    CHECK(selected());
}

void the_newest_activation_wins() {
    Scene s;
    call(intui(), intuition_lvo::ActivateWindow, {{Reg::A0, s.second}});
    lock_rom(s.layer(s.first));
    const u32 other = s.tasks.spawn([&] {
        call(intui(), intuition_lvo::ActivateWindow, {{Reg::A0, s.first}});
        call(intui(), intuition_lvo::ActivateWindow, {{Reg::A0, s.second}});
    });
    CHECK(s.run(other));
    unlock_rom(s.layer(s.first));
    g_intuition.run_input();
    CHECK_EQ(g_intuition.active_window(), s.second);
}

void a_move_waits_for_a_locked_layer_without_holding_up_its_caller() {
    Scene s;
    lock_rom(s.layer(s.first));
    const u32 other = s.tasks.spawn([&] {
        call(intui(), intuition_lvo::MoveWindow,
             {{Reg::A0, s.second}, {Reg::D0, 10}, {Reg::D1, 0}});
    });
    CHECK(s.run(other));
    CHECK(g_exec.scheduler().find(other) < 0);
    CHECK_EQ(s.left(s.second), 150u);
    g_intuition.run_input();
    CHECK_EQ(s.left(s.second), 150u);
    unlock_rom(s.layer(s.first));
    g_intuition.run_input();
    CHECK_EQ(s.left(s.second), 160u);
}

void the_input_task_moves_a_window_once_the_layers_are_free() {
    Scene s;
    CHECK(g_intuition.start_input_task());
    const u32 holder = s.tasks.spawn([&] {
        lock_rom(s.layer(s.first));
        wait_go();
        unlock_rom(s.layer(s.first));
    });
    CHECK(s.run(holder));
    call(intui(), intuition_lvo::MoveWindow,
         {{Reg::A0, s.second}, {Reg::D0, 10}, {Reg::D1, 0}});
    (void)s.run(g_intuition.input_task());
    CHECK_EQ(s.left(s.second), 150u);
    s.go(holder);
    (void)s.run(g_intuition.input_task());
    CHECK_EQ(s.left(s.second), 160u);
}

void a_holder_moves_its_own_window_at_once() {
    Scene s;
    lock_rom(s.layer(s.second));
    call(intui(), intuition_lvo::MoveWindow,
         {{Reg::A0, s.second}, {Reg::D0, 10}, {Reg::D1, 0}});
    CHECK_EQ(s.left(s.second), 160u);
    unlock_rom(s.layer(s.second));
}

void window_depth_waits_for_the_layer_info() {
    Scene s;
    CHECK_EQ(s.r.get32(s.screen + sc_FirstWindow), s.second);
    call(layers(), layers_lvo::LockLayerInfo, {{Reg::A0, s.layer_info()}});
    const u32 other = s.tasks.spawn(
        [&] { call(intui(), intuition_lvo::WindowToFront, {{Reg::A0, s.first}}); });
    CHECK(s.run(other));
    CHECK_EQ(s.r.get32(s.screen + sc_FirstWindow), s.second);
    call(layers(), layers_lvo::UnlockLayerInfo, {{Reg::A0, s.layer_info()}});
    g_intuition.run_input();
    CHECK_EQ(s.r.get32(s.screen + sc_FirstWindow), s.first);
}

void opening_a_window_waits_for_a_locked_layer() {
    Scene s;
    lock_rom(s.layer(s.first));
    u32 opened = 0;
    const u32 other = s.tasks.spawn([&] { opened = s.open_window(s.screen, 40, 100); });
    CHECK(s.run(other));
    CHECK_EQ(opened, 0u);
    CHECK_EQ(s.r.get32(s.screen + sc_FirstWindow), s.second);
    unlock_rom(s.layer(s.first));
    CHECK(s.run(other));
    CHECK(opened != 0);
    CHECK(s.listed(opened));
}

void closing_a_window_waits_for_a_locked_layer() {
    Scene s;
    lock_rom(s.layer(s.first));
    bool done = false;
    const u32 other = s.tasks.spawn([&] {
        call(intui(), intuition_lvo::CloseWindow, {{Reg::A0, s.second}});
        done = true;
    });
    CHECK(s.run(other));
    CHECK(!done);
    CHECK(s.listed(s.second));
    // What the waiting close has goes to a holder that blocks on it, and the
    // rest is free to take.
    call(layers(), layers_lvo::LockLayerInfo, {{Reg::A0, s.layer_info()}});
    CHECK_EQ(attempt_rom(s.layer(s.second)), 1u);
    unlock_rom(s.layer(s.second));
    call(layers(), layers_lvo::UnlockLayerInfo, {{Reg::A0, s.layer_info()}});
    unlock_rom(s.layer(s.first));
    CHECK(s.run(other));
    CHECK(done);
    CHECK(!s.listed(s.second));
}

void closing_a_window_wakes_those_waiting_for_its_layer() {
    Scene s;
    const u32 layer = s.layer(s.second);
    const u32 rp = s.rp(s.second);
    lock_rom(layer);
    bool done = false;
    const u32 other = s.tasks.spawn([&] {
        fill(rp, 3);
        done = true;
    });
    CHECK(s.run(other));
    CHECK(!done);
    call(intui(), intuition_lvo::CloseWindow, {{Reg::A0, s.second}});
    CHECK(s.run(other));
    CHECK(done);
}

void a_removed_tasks_window_closes_once_its_layers_are_free() {
    Scene s;
    CHECK(g_exec.add_timer_drop_hook(
        [](void*, u32 task) { g_intuition.reclaim_owned_by(task); }, nullptr));
    u32 window = 0;
    const u32 owner = s.tasks.spawn([&] {
        window = s.open_window(s.screen, 40, 100);
        wait_go();
    });
    CHECK(s.run(owner));
    lock_rom(s.layer(s.first));
    call(execlib(), exec_lvo::RemTask, {{Reg::A1, owner}});
    CHECK(s.listed(window));
    g_intuition.run_input();
    CHECK(s.listed(window));
    unlock_rom(s.layer(s.first));
    g_intuition.run_input();
    CHECK(!s.listed(window));
}

void window_titles_wait_for_the_layer() {
    Scene s;
    lock_rom(s.layer(s.first));
    s.r.str(kText, "Mine");
    const u32 other = s.tasks.spawn([&] {
        call(intui(), intuition_lvo::SetWindowTitles,
             {{Reg::A0, s.first}, {Reg::A1, kText}, {Reg::A2, 0xFFFFFFFF}});
    });
    CHECK(s.run(other));
    CHECK_EQ(s.r.get32(s.first + wd_Title), 0u);
    unlock_rom(s.layer(s.first));
    CHECK(s.run(other));
    CHECK_EQ(s.r.get32(s.first + wd_Title), kText);
}

void begin_refresh_locks_the_window_layer() {
    Scene s;
    const u32 other = s.tasks.spawn([&] {
        call(intui(), intuition_lvo::BeginRefresh, {{Reg::A0, s.first}});
        wait_go();
        call(intui(), intuition_lvo::EndRefresh, {{Reg::A0, s.first}, {Reg::D0, 1}});
        wait_go();
    });
    CHECK(s.run(other));
    CHECK(!free_for_others(s, s.layer(s.first)));
    s.go(other);
    CHECK(free_for_others(s, s.layer(s.first)));
    s.go(other);
}

void obtain_gir_port_locks_the_gadgets_window() {
    Scene s;
    const u32 info = g_intuition.make_gadget_info(s.first);
    CHECK(info != 0);
    const u32 rp = call(intui(), intuition_lvo::ObtainGIRPort, {{Reg::A0, info}});
    CHECK(rp != 0);
    CHECK_EQ(s.r.get32(rp + rp_Layer), s.layer(s.first));
    const std::vector<u8> before = s.pixels(s.first);
    bool done = false;
    const u32 other = s.tasks.spawn([&] {
        fill(s.rp(s.first), 3);
        done = true;
    });
    CHECK(s.run(other));
    CHECK(!done);
    CHECK(s.pixels(s.first) == before);
    call(intui(), intuition_lvo::ReleaseGIRPort, {{Reg::A0, rp}});
    CHECK(s.run(other));
    CHECK(done);
}

// A menu strip of one title without items.
u32 menu_strip(Scene& s) {
    for (u32 i = 0; i < 30; ++i) {
        s.r.put8(kMenu + i, 0);
    }
    s.r.put16(kMenu + 8, 80);   // Width
    s.r.put16(kMenu + 10, 10);  // Height
    s.r.put16(kMenu + 12, 1);   // MENUENABLED
    s.r.put32(kMenu + 14, s.r.str(kText, "Locks Menu"));
    return kMenu;
}

void menus_wait_for_a_locked_layer() {
    Scene s;
    CHECK(g_intuition.start_input_task());
    g_intuition.set_menu_strip(s.first, menu_strip(s));
    g_intuition.pointer_event(20, 25, kMouseLeft, kMouseLeft, 0, false);
    g_intuition.pointer_event(20, 25, 0, 0, kMouseLeft, false);
    CHECK(s.run(g_intuition.input_task()));
    CHECK_EQ(g_intuition.active_window(), s.first);
    const u32 holder = s.tasks.spawn([&] {
        lock_rom(s.layer(s.second));
        wait_go();
        unlock_rom(s.layer(s.second));
    });
    CHECK(s.run(holder));
    const std::vector<u8> before = s.bytes(s.screen + sc_BitMap);
    g_intuition.pointer_event(20, 2, kMouseRight, kMouseRight, 0, true);
    CHECK(s.run(g_intuition.input_task()));
    CHECK(s.bytes(s.screen + sc_BitMap) == before);
    s.go(holder);
    (void)s.run(g_intuition.input_task());
    CHECK(s.bytes(s.screen + sc_BitMap) != before);
}

// A scene whose active first window has a menu with one item and hears of
// picks, the menus run by the input task.
struct MenuScene : Scene {
    static constexpr u32 kItem = kMenu + 0x40;
    static constexpr u32 kStripAt = 28;  // Window.MenuStrip
    static constexpr u32 kPick = 0xF800;

    u32 port = 0;
    std::vector<u8> closed;  // the screen before the menus opened

    MenuScene() {
        call(intui(), intuition_lvo::ActivateWindow, {{Reg::A0, first}});
        call(intui(), intuition_lvo::ModifyIDCMP, {{Reg::A0, first}, {Reg::D0, 0x100}});
        port = r.get32(first + wd_UserPort);
        CHECK(port != 0);
        strip(*this);
        CHECK(g_intuition.start_input_task());
        g_intuition.set_menu_strip(first, kMenu);
        closed = bytes(screen + sc_BitMap);
    }

    static void strip(Scene& s) {
        menu_strip(s);
        for (u32 i = 0; i < 34; ++i) {
            s.r.put8(kItem + i, 0);
        }
        s.r.put32(kMenu + 18, kItem);  // FirstItem
        s.r.put16(kItem + 8, 70);      // Width
        s.r.put16(kItem + 10, 10);     // Height
        s.r.put16(kItem + 12, 0x0052);  // ITEMTEXT, ITEMENABLED, HIGHCOMP
    }

    void input() { (void)run(g_intuition.input_task()); }

    void open_menus() {
        g_intuition.pointer_event(20, 2, kMouseRight, kMouseRight, 0, true);
        input();
        CHECK(open());
    }
    // The item lies in the box below the bar, past the box's frame.
    void pick_the_item() {
        const i32 y = static_cast<i32>(r.get8(screen + sc_BarHeight)) + 7;
        g_intuition.pointer_event(20, y, kMouseRight, 0, 0, true);
        g_intuition.pointer_event(20, y, 0, 0, kMouseRight, false);
        input();
    }

    bool open() const { return bytes(screen + sc_BitMap) != closed; }
    u32 strip_of(u32 window) const { return r.get32(window + kStripAt); }

    // The code of the next message, 0 without one.
    u32 picked() {
        const u32 message = call(execlib(), exec_lvo::GetMsg, {{Reg::A0, port}});
        if (message == 0) {
            return 0;
        }
        const u32 code = r.get16(message + im_Code);
        call(execlib(), exec_lvo::ReplyMsg, {{Reg::A1, message}});
        return code;
    }

    u32 clearer(u32 window, bool& done) {
        const u32 task = tasks.spawn([window, &done] {
            call(intui(), intuition_lvo::ClearMenuStrip, {{Reg::A0, window}});
            done = true;
        });
        CHECK(run(task));
        return task;
    }
};

// A program that changes a menu strip waits until the user has finished with
// the menus, its own window's or another's.
void a_strip_change_waits_for_the_open_menus() {
    MenuScene s;
    s.open_menus();
    bool cleared = false;
    const u32 program = s.clearer(s.first, cleared);
    bool set = false;
    const u32 other = s.tasks.spawn([&] {
        call(intui(), intuition_lvo::SetMenuStrip, {{Reg::A0, s.second}, {Reg::A1, kMenu}});
        set = true;
    });
    CHECK(s.run(other));
    CHECK(!cleared && !set);
    CHECK(Tasks::waiting(program) && Tasks::waiting(other));
    CHECK_EQ(s.strip_of(s.first), kMenu);
    CHECK_EQ(s.strip_of(s.second), 0u);
    CHECK(s.open());
    CHECK_EQ(s.picked(), 0u);

    s.pick_the_item();
    (void)s.run(program);
    (void)s.run(other);
    CHECK(cleared && set);
    CHECK_EQ(s.strip_of(s.first), 0u);
    CHECK_EQ(s.strip_of(s.second), kMenu);
    CHECK_EQ(s.picked(), MenuScene::kPick);
    CHECK(!s.open());
}

// The menus keep nobody out once they are closed again.
void a_strip_changes_at_once_while_no_menu_is_open() {
    MenuScene s;
    bool cleared = false;
    s.clearer(s.first, cleared);
    CHECK(cleared);
    CHECK_EQ(s.strip_of(s.first), 0u);
    g_intuition.set_menu_strip(s.first, kMenu);
    s.open_menus();
    s.pick_the_item();
    bool again = false;
    s.clearer(s.first, again);
    CHECK(again);
}

// Input needs IntuitionBase's lock, so its holder cannot wait for the user:
// the menus of the window close instead.
void a_holder_of_lock_ibase_closes_the_menus_it_changes() {
    MenuScene s;
    s.open_menus();
    bool cleared = false;
    const u32 program = s.tasks.spawn([&] {
        call(intui(), intuition_lvo::LockIBase);
        call(intui(), intuition_lvo::ClearMenuStrip, {{Reg::A0, s.first}});
        cleared = true;
        call(intui(), intuition_lvo::UnlockIBase);
    });
    CHECK(s.run(program));
    CHECK(cleared);
    CHECK_EQ(s.strip_of(s.first), 0u);
    CHECK(!s.open());
    s.input();
    bool next = false;
    s.clearer(s.second, next);
    CHECK(next);
    s.pick_the_item();
    CHECK_EQ(s.picked(), 0u);
}

// While the menus are open the input task waits for no layer, whose holder
// may be waiting for the menus.
void open_menus_close_while_a_layer_holder_waits_for_them() {
    MenuScene s;
    s.open_menus();
    bool cleared = false;
    const u32 holder = s.tasks.spawn([&] {
        lock_rom(s.layer(s.second));
        call(intui(), intuition_lvo::ClearMenuStrip, {{Reg::A0, s.first}});
        cleared = true;
        unlock_rom(s.layer(s.second));
    });
    CHECK(s.run(holder));
    CHECK(!cleared);
    call(intui(), intuition_lvo::MoveWindow,
         {{Reg::A0, s.second}, {Reg::D0, 10}, {Reg::D1, 0}});
    s.input();
    CHECK_EQ(s.left(s.second), 150u);
    s.pick_the_item();
    (void)s.run(holder);
    s.input();
    CHECK(cleared);
    CHECK_EQ(s.picked(), MenuScene::kPick);
    CHECK_EQ(s.left(s.second), 160u);
}

// A window closed under open menus takes them along, and a change of its
// strip that waited writes nothing.
void closing_the_menus_window_lets_a_waiting_change_go() {
    MenuScene s;
    s.open_menus();
    bool set = false;
    const u32 program = s.tasks.spawn([&] {
        call(intui(), intuition_lvo::SetMenuStrip, {{Reg::A0, s.first}, {Reg::A1, kMenu}});
        set = true;
    });
    CHECK(s.run(program));
    CHECK(!set);
    call(intui(), intuition_lvo::CloseWindow, {{Reg::A0, s.first}});
    s.input();
    (void)s.run(program);
    CHECK(set);
    CHECK(!g_intuition.window_open(s.first));
}

// A removed waiter leaves nothing behind, and the menus stay with the user.
void a_removed_task_stops_waiting_for_the_menus() {
    MenuScene s;
    s.open_menus();
    bool cleared = false;
    const u32 program = s.clearer(s.first, cleared);
    call(execlib(), exec_lvo::RemTask, {{Reg::A1, program}});
    CHECK(s.open());
    s.pick_the_item();
    CHECK(!cleared);
    CHECK_EQ(s.strip_of(s.first), kMenu);
    CHECK_EQ(s.picked(), MenuScene::kPick);
    bool next = false;
    s.clearer(s.first, next);
    CHECK(next);
}

// --- public screens ------------------------------------------------------

u32 lock_pub() { return call(intui(), intuition_lvo::LockPubScreen); }
void unlock_pub(u32 screen) {
    call(intui(), intuition_lvo::UnlockPubScreen, {{Reg::A1, screen}});
}
u32 close_screen(u32 screen) {
    return call(intui(), intuition_lvo::CloseScreen, {{Reg::A0, screen}});
}

void a_locked_public_screen_does_not_close() {
    Scene s(false);
    CHECK_EQ(lock_pub(), s.screen);
    CHECK_EQ(lock_pub(), s.screen);
    CHECK_EQ(close_screen(s.screen), 0u);
    unlock_pub(s.screen);
    CHECK_EQ(close_screen(s.screen), 0u);
    s.r.str(kText, "Workbench");
    call(intui(), intuition_lvo::UnlockPubScreen, {{Reg::A0, kText}});
    CHECK_EQ(close_screen(s.screen), 1u);
}

void close_workbench_refuses_with_visitors() {
    Scene s(false);
    g_intuition.set_workbench_hooks(Intuition::WorkbenchHooks{nullptr, nullptr, nullptr});
    CHECK_EQ(lock_pub(), s.screen);
    CHECK_EQ(call(intui(), intuition_lvo::CloseWorkBench), 0u);
    unlock_pub(s.screen);
    CHECK_EQ(call(intui(), intuition_lvo::CloseWorkBench), 1u);
}

void the_public_screen_list_lock_keeps_others_out() {
    Scene s(false);
    CHECK(call(intui(), intuition_lvo::LockPubScreenList) != 0);
    bool listed = false;
    bool visited = false;
    const u32 lister = s.tasks.spawn([&] {
        CHECK(call(intui(), intuition_lvo::LockPubScreenList) != 0);
        listed = true;
        call(intui(), intuition_lvo::UnlockPubScreenList);
    });
    const u32 visitor = s.tasks.spawn([&] {
        const u32 screen = lock_pub();
        visited = true;
        unlock_pub(screen);
    });
    CHECK(s.run(lister));
    (void)s.run(visitor);
    CHECK(!listed);
    CHECK(!visited);
    call(intui(), intuition_lvo::UnlockPubScreenList);
    (void)s.run(lister);
    (void)s.run(visitor);
    CHECK(listed);
    CHECK(visited);
}

void a_removed_task_gives_up_its_visit() {
    Scene s(false);
    const u32 other = s.tasks.spawn([&] {
        CHECK_EQ(lock_pub(), s.screen);
        wait_go();
    });
    CHECK(s.run(other));
    CHECK_EQ(close_screen(s.screen), 0u);
    call(execlib(), exec_lvo::RemTask, {{Reg::A1, other}});
    CHECK_EQ(close_screen(s.screen), 1u);
}

// struct PubScreenNode (intuition/screens.h).
constexpr u32 psn_Screen = 14;
constexpr u32 psn_VisitorCount = 22;
constexpr u32 psn_SigTask = 24;
constexpr u32 psn_SigBit = 28;

// A public screen "Shared" that is not private, opened with the tags as well,
// and its PubScreenNode, the last of the list.
struct SharedScreen {
    u32 screen = 0;
    u32 node = 0;

    SharedScreen(Scene& s, u32 tag, u32 data, u32 second_tag = TAG_DONE, u32 second = 0) {
        const u32 name = s.r.str(kText, "Shared");
        screen = g_intuition.open_screen(
            kNewScreen, s.r.tags(kTags, {{SA_PubName, name}, {tag, data},
                                         {second_tag, second}, {TAG_DONE, 0}}));
        CHECK(screen != 0);
        call(intui(), intuition_lvo::PubScreenStatus, {{Reg::A0, screen}, {Reg::D0, 0}});
        const u32 list = call(intui(), intuition_lvo::LockPubScreenList);
        call(intui(), intuition_lvo::UnlockPubScreenList);
        node = s.r.get32(list + LH_TAILPRED);
        CHECK_EQ(s.r.get32(node + psn_Screen), screen);
    }
};

// The signals the running task got since the last call.
u32 take_signals() { return g_exec.set_signal(0, 0xFFFFFFFF); }

u32 lock_named(Scene& s, const char* name) {
    return call(intui(), intuition_lvo::LockPubScreen, {{Reg::A0, s.r.str(kText, name)}});
}

void the_last_visitor_to_leave_signals_the_owner() {
    constexpr u32 kSignal = 20;
    Scene s(false);
    const SharedScreen shared(s, SA_PubSig, kSignal);
    CHECK(g_exec.this_task() != 0);
    CHECK_EQ(s.r.get32(shared.node + psn_SigTask), g_exec.this_task());
    CHECK_EQ(s.r.get8(shared.node + psn_SigBit), kSignal);
    const auto open_visitor = [&] {
        s.r.put16(kNewWindow + nw_Width, 100);
        s.r.put16(kNewWindow + nw_Height, 60);
        const u32 window = g_intuition.open_window(
            kNewWindow, s.r.tags(kTags, {{WA_PubScreen, shared.screen}, {TAG_DONE, 0}}));
        CHECK(window != 0);
        return window;
    };

    (void)take_signals();
    const u32 visitor = open_visitor();
    CHECK_EQ(lock_named(s, "Shared"), shared.screen);
    g_intuition.close_window(visitor);
    CHECK_EQ(take_signals(), 0u);  // the lock stays
    unlock_pub(shared.screen);
    CHECK_EQ(take_signals(), 1u << kSignal);
    g_intuition.close_window(open_visitor());
    CHECK_EQ(take_signals(), 1u << kSignal);
    // The program's own window is no visitor.
    g_intuition.close_window(s.open_window(shared.screen, 10, 20));
    CHECK_EQ(take_signals(), 0u);
}

void a_public_task_without_a_signal_gets_none() {
    Scene s(false);
    const SharedScreen shared(s, SA_PubTask, g_exec.this_task());
    CHECK_EQ(s.r.get32(shared.node + psn_SigTask), g_exec.this_task());
    CHECK_EQ(s.r.get8(shared.node + psn_SigBit), 0xFFu);
    (void)take_signals();
    CHECK_EQ(lock_named(s, "Shared"), shared.screen);
    unlock_pub(shared.screen);
    CHECK_EQ(take_signals(), 0u);
}

void a_task_that_goes_is_not_told_of_visitors() {
    Scene s(false);
    const u32 other = s.tasks.spawn([] { wait_go(); });
    CHECK(s.run(other));
    const SharedScreen shared(s, SA_PubSig, 20, SA_PubTask, other);
    CHECK_EQ(s.r.get32(shared.node + psn_SigTask), other);
    call(execlib(), exec_lvo::RemTask, {{Reg::A1, other}});
    CHECK_EQ(s.r.get32(shared.node + psn_SigTask), 0u);
}

// The nodes change under the list's lock alone: a visitor's window that opens
// while another task holds it is counted once the lock is free.
void a_visitor_is_counted_once_the_list_is_free() {
    Scene s(false);
    const SharedScreen shared(s, SA_PubSig, 20);
    const u32 lister = s.tasks.spawn([] {
        call(intui(), intuition_lvo::LockPubScreenList);
        wait_go();
        call(intui(), intuition_lvo::UnlockPubScreenList);
    });
    CHECK(s.run(lister));
    s.r.put16(kNewWindow + nw_Width, 100);
    s.r.put16(kNewWindow + nw_Height, 60);
    CHECK(g_intuition.open_window(
              kNewWindow, s.r.tags(kTags, {{WA_PubScreen, shared.screen}, {TAG_DONE, 0}})) != 0);
    CHECK_EQ(s.r.get16(shared.node + psn_VisitorCount), 0u);
    s.go(lister);
    g_intuition.run_input();
    CHECK_EQ(s.r.get16(shared.node + psn_VisitorCount), 1u);
}

// Two tasks open a screen of one name: the one that waits for the list finds
// the name taken.
void a_name_taken_during_the_wait_for_the_list_is_refused() {
    constexpr u32 kError = kValues;
    Scene s(false);
    const u32 name = s.r.str(kText, "Shared");
    const u32 tags = s.r.tags(
        kTags, {{SA_PubName, name}, {SA_ErrorCode, kError}, {TAG_DONE, 0}});
    s.r.put32(kError, 0);
    call(intui(), intuition_lvo::LockPubScreenList);
    bool done = false;
    u32 late = 0;
    const u32 second = s.tasks.spawn([&] {
        late = g_intuition.open_screen(kNewScreen, tags);
        done = true;
    });
    (void)s.run(second);
    CHECK(!done);
    const u32 screen = g_intuition.open_screen(kNewScreen, tags);
    CHECK(screen != 0);
    call(intui(), intuition_lvo::UnlockPubScreenList);
    (void)s.run(second);
    CHECK(done);
    CHECK_EQ(late, 0u);
    CHECK_EQ(s.r.get32(kError), OSERR_PUBNOTUNIQUE);
    CHECK_EQ(g_intuition.front_screen(), screen);
}

// --- the DOS list ------------------------------------------------------------

u32 lock_list(u32 flags) { return call(doslib(), dos_lvo::LockDosList, {{Reg::D1, flags}}); }
u32 attempt_list(u32 flags) {
    return call(doslib(), dos_lvo::AttemptLockDosList, {{Reg::D1, flags}});
}
void unlock_list(u32 flags) { call(doslib(), dos_lvo::UnLockDosList, {{Reg::D1, flags}}); }

void readers_share_the_dos_list_and_a_writer_waits() {
    Scene s(false);
    const u32 read = LDF_READ | LDF_ASSIGNS;
    const u32 write = LDF_WRITE | LDF_ASSIGNS;
    CHECK(lock_list(read) != 0);
    bool shared = false;
    const u32 reader = s.tasks.spawn([&] {
        CHECK(lock_list(read) != 0);
        shared = true;
        wait_go();
        unlock_list(read);
    });
    CHECK(s.run(reader));
    CHECK(shared);
    bool written = false;
    const u32 writer = s.tasks.spawn([&] {
        CHECK(lock_list(write) != 0);
        written = true;
        unlock_list(write);
    });
    CHECK(s.run(writer));
    CHECK(!written);
    unlock_list(read);
    (void)s.run(writer);
    CHECK(!written);
    s.go(reader);
    (void)s.run(writer);
    CHECK(written);
}

void attempt_lock_dos_list_fails_while_another_writes() {
    Scene s(false);
    CHECK(lock_list(LDF_WRITE | LDF_ALL) != 0);
    const u32 other = s.tasks.spawn([&] {
        CHECK_EQ(attempt_list(LDF_READ | LDF_ALL), 0u);
        CHECK_EQ(attempt_list(LDF_WRITE | LDF_DEVICES), 0u);
        unlock_list(LDF_WRITE | LDF_ALL);  // not the holder
        CHECK_EQ(attempt_list(LDF_READ | LDF_ALL), 0u);
    });
    CHECK(s.run(other));
    CHECK(attempt_list(LDF_READ | LDF_ALL) != 0);  // the writer nests
    unlock_list(LDF_READ | LDF_ALL);
    unlock_list(LDF_WRITE | LDF_ALL);
    const u32 after = s.tasks.spawn([&] {
        CHECK(attempt_list(LDF_READ | LDF_ALL) != 0);
        CHECK(attempt_list(LDF_READ | LDF_ALL) != 0);
    });
    CHECK(s.run(after));
}

u32 lock_record(u32 fh, u32 ticks) {
    return call(doslib(), dos_lvo::LockRecord,
                {{Reg::D1, fh}, {Reg::D2, 0}, {Reg::D3, 10}, {Reg::D4, 0}, {Reg::D5, ticks}});
}

// A task waiting for a record gets it when the holder gives it back, and
// fails when its own handle closes meanwhile.
void a_record_lock_waits_until_the_record_is_given_back() {
    Scene s(false);
    s.r.str(kText, "RAM:Rec");
    const auto open = [&](u32 mode) {
        const u32 fh = call(doslib(), dos_lvo::Open, {{Reg::D1, kText}, {Reg::D2, mode}});
        CHECK(fh != 0);
        return fh;
    };
    const auto close = [&](u32 fh) {
        CHECK(call(doslib(), dos_lvo::Close, {{Reg::D1, fh}}) != 0);
    };
    close(open(MODE_NEWFILE));
    const u32 holder = open(MODE_OLDFILE);
    const u32 waiter = open(MODE_OLDFILE);
    CHECK(lock_record(holder, 0) != 0);
    bool done = false;
    u32 result = 0;
    const auto wait_for_record = [&] {
        done = false;
        const u32 task = s.tasks.spawn([&] {
            result = lock_record(waiter, 500);
            done = true;
        });
        (void)s.run(task);
        CHECK(!done);
        CHECK(Tasks::waiting(task));
        return task;
    };

    u32 task = wait_for_record();
    CHECK(call(doslib(), dos_lvo::UnLockRecord,
               {{Reg::D1, holder}, {Reg::D2, 0}, {Reg::D3, 10}}) != 0);
    (void)s.run(task);
    CHECK(done);
    CHECK_EQ(result, DOSTRUE);
    CHECK(call(doslib(), dos_lvo::UnLockRecord,
               {{Reg::D1, waiter}, {Reg::D2, 0}, {Reg::D3, 10}}) != 0);

    CHECK(lock_record(holder, 0) != 0);
    task = wait_for_record();
    close(waiter);
    (void)s.run(task);
    CHECK(done);
    CHECK_EQ(result, 0u);
    close(holder);
}

u32 find_entry(u32 head, const char* name, u32 flags, u32 at) {
    native::Bus b(*Tasks::machine);
    for (u32 i = 0; i <= std::strlen(name); ++i) {
        b.w8(at + i, static_cast<u8>(name[i]));
    }
    return call(doslib(), dos_lvo::FindDosEntry,
                {{Reg::D1, head}, {Reg::D2, at}, {Reg::D3, flags}});
}

void changes_to_the_dos_list_wait_for_its_lock() {
    Scene s(false);
    const u32 head = lock_list(LDF_READ | LDF_ALL);
    CHECK(head != 0);
    s.r.str(kText, "TEST");
    s.r.str(kText + 0x20, "RAM:");
    s.r.str(kText + 0x40, "NEW");
    bool assigned = false;
    bool added = false;
    const u32 assigner = s.tasks.spawn([&] {
        CHECK(call(doslib(), dos_lvo::AssignPath,
                   {{Reg::D1, kText}, {Reg::D2, kText + 0x20}}) != 0);
        assigned = true;
    });
    const u32 adder = s.tasks.spawn([&] {
        const u32 entry = call(doslib(), dos_lvo::MakeDosEntry,
                               {{Reg::D1, kText + 0x40}, {Reg::D2, DLT_DEVICE}});
        CHECK(entry != 0);
        CHECK(call(doslib(), dos_lvo::AddDosEntry, {{Reg::D1, entry}}) != 0);
        added = true;
    });
    CHECK(s.run(assigner));
    (void)s.run(adder);
    CHECK(!assigned);
    CHECK(!added);
    CHECK_EQ(find_entry(head, "TEST", LDF_ASSIGNS, kValues), 0u);
    CHECK_EQ(find_entry(head, "NEW", LDF_DEVICES, kValues), 0u);
    unlock_list(LDF_READ | LDF_ALL);
    (void)s.run(assigner);
    (void)s.run(adder);
    CHECK(assigned);
    CHECK(added);
    const u32 again = lock_list(LDF_READ | LDF_ALL);
    CHECK(find_entry(again, "TEST", LDF_ASSIGNS, kValues) != 0);
    CHECK(find_entry(again, "NEW", LDF_DEVICES, kValues) != 0);
    unlock_list(LDF_READ | LDF_ALL);
}

void a_disk_change_waits_for_the_dos_list() {
    Scene s(false);
    const u32 reader = s.tasks.spawn([&] {
        CHECK(lock_list(LDF_READ | LDF_VOLUMES) != 0);
        wait_go();
        unlock_list(LDF_READ | LDF_VOLUMES);
    });
    CHECK(s.run(reader));
    CHECK(g_dos.has_disk(0));
    {
        // As the poll changes disks, where nothing may wait.
        const SchedBusy busy(g_exec);
        CHECK(!g_dos.replace_disk(0, nullptr));
    }
    CHECK(g_dos.has_disk(0));
    s.go(reader);
    {
        const SchedBusy busy(g_exec);
        CHECK(g_dos.replace_disk(0, nullptr));
    }
    CHECK(!g_dos.has_disk(0));
}

void a_poll_leaves_the_disk_the_interrupted_task_has_locked() {
    Scene s(false);
    const u32 holder = s.tasks.spawn([&] {
        CHECK(lock_list(LDF_READ | LDF_VOLUMES) != 0);
        {
            // A poll runs as the task it interrupts.
            const SchedBusy busy(g_exec);
            CHECK(!g_dos.disk_change_possible());
            CHECK(!g_dos.replace_disk(0, nullptr));
        }
        unlock_list(LDF_READ | LDF_VOLUMES);
        const SchedBusy busy(g_exec);
        CHECK(g_dos.disk_change_possible());
        CHECK(g_dos.replace_disk(0, nullptr));
    });
    CHECK(s.run(holder));
    CHECK(!g_dos.has_disk(0));
}

void a_late_assign_is_followed_unbound_while_the_list_is_held() {
    Scene s(false);
    s.r.str(kText, "LATE");
    s.r.str(kText + 0x20, "RAM:");
    s.r.str(kText + 0x40, "LATE:");
    CHECK(call(doslib(), dos_lvo::AssignLate,
               {{Reg::D1, kText}, {Reg::D2, kText + 0x20}}) != 0);
    const u32 reader = s.tasks.spawn([&] {
        CHECK(lock_list(LDF_READ | LDF_ASSIGNS) != 0);
        wait_go();
        unlock_list(LDF_READ | LDF_ASSIGNS);
    });
    CHECK(s.run(reader));
    const auto type = [&] {
        const u32 head = lock_list(LDF_READ | LDF_ASSIGNS);
        const u32 entry = find_entry(head, "LATE", LDF_ASSIGNS, kValues);
        CHECK(entry != 0);
        const u32 t = s.r.get32(entry + dol_Type);
        unlock_list(LDF_READ | LDF_ASSIGNS);
        return t;
    };
    const auto lock_it = [&] {
        const u32 lock = call(doslib(), dos_lvo::Lock,
                              {{Reg::D1, kText + 0x40}, {Reg::D2, static_cast<u32>(-2)}});
        CHECK(lock != 0);
        call(doslib(), dos_lvo::UnLock, {{Reg::D1, lock}});
    };
    lock_it();
    CHECK_EQ(type(), DLT_LATE);
    s.go(reader);
    lock_it();
    CHECK_EQ(type(), DLT_DIRECTORY);
}

// --- cybergraphics -------------------------------------------------------------

u32 lock_bitmap(u32 bitmap) {
    Tasks::machine->mem.write32(kTags, 0);
    return call(cgx(), cybergraphics_lvo::LockBitMapTagList,
                {{Reg::A0, bitmap}, {Reg::A1, kTags}});
}
void unlock_bitmap(u32 handle) {
    call(cgx(), cybergraphics_lvo::UnLockBitMap, {{Reg::A0, handle}});
}

// A deep bitmap and a RastPort over it.
std::pair<u32, u32> deep_rastport(Scene& s) {
    const u32 bitmap = g_graphics.alloc_deep_bitmap(64, 32, PixFmt::Rgb16);
    CHECK(bitmap != 0);
    const u32 rp = kData + 0x600;
    call(gfx(), graphics_lvo::InitRastPort, {{Reg::A1, rp}});
    s.r.put32(rp + rp_BitMap, bitmap);
    return {bitmap, rp};
}

void a_locked_bitmap_keeps_others_out() {
    Scene s;
    const auto [bitmap, rp] = deep_rastport(s);
    const u32 source = g_graphics.alloc_deep_bitmap(8, 8, PixFmt::Rgb16);
    const u32 handle = lock_bitmap(bitmap);
    CHECK(handle != 0);
    bool locked = false;
    bool drawn = false;
    bool blitted = false;
    const u32 locker = s.tasks.spawn([&, bitmap = bitmap] {
        CHECK(lock_bitmap(bitmap) != 0);
        locked = true;
        unlock_bitmap(bitmap);
    });
    const u32 drawer = s.tasks.spawn([&, rp = rp] {
        fill(rp, 3, 0, 0, 7, 7);
        drawn = true;
    });
    const u32 blitter = s.tasks.spawn([&, bitmap = bitmap] {
        call(gfx(), graphics_lvo::BltBitMap,
             {{Reg::A0, source},
              {Reg::A1, bitmap},
              {Reg::D4, 8},
              {Reg::D5, 8},
              {Reg::D6, 0x50},
              {Reg::D7, 0xFF}});
        blitted = true;
    });
    const std::vector<u8> before = s.bytes(bitmap);
    CHECK(s.run(locker));
    (void)s.run(drawer);
    (void)s.run(blitter);
    CHECK(!locked && !drawn && !blitted);
    CHECK(s.bytes(bitmap) == before);
    unlock_bitmap(handle);
    (void)s.run(locker);
    (void)s.run(drawer);
    (void)s.run(blitter);
    CHECK(locked && drawn && blitted);
}

void a_bitmap_locked_by_picasso96_keeps_others_out() {
    Scene s;
    const u32 p96 = g_exec.open_library("Picasso96API.library", 0);
    CHECK(p96 != 0);
    const u32 bitmap = deep_rastport(s).first;
    const u32 info = kData + 0x700;
    const auto lock = [&](u32 size) {
        return call(p96, picasso96_lvo::p96LockBitMap,
                    {{Reg::A0, bitmap}, {Reg::A1, info}, {Reg::D0, size}});
    };
    const auto unlock = [&](u32 held) {
        call(p96, picasso96_lvo::p96UnlockBitMap, {{Reg::A0, bitmap}, {Reg::D0, held}});
    };
    // Too small a buffer leaves the bitmap free.
    CHECK_EQ(lock(p96::RenderInfo_SIZEOF - 1), 0u);
    const u32 held = lock(p96::RenderInfo_SIZEOF);
    CHECK(held != 0);
    bool locked = false;
    const u32 locker = s.tasks.spawn([&] {
        CHECK(lock_bitmap(bitmap) != 0);
        locked = true;
        unlock_bitmap(bitmap);
    });
    CHECK(s.run(locker));
    CHECK(!locked);
    // A lock that was not had frees nothing.
    unlock(0);
    (void)s.run(locker);
    CHECK(!locked);
    unlock(held);
    (void)s.run(locker);
    CHECK(locked);
}

struct DeepScene : Scene {
    u32 window = 0;
    u32 deep_screen = 0;

    DeepScene() : Scene(false) {
        display_modes::configure_hombre(1920, 1080, 512ull << 20);
        const u32 tags = kTags + 0x40;
        const std::pair<u32, u32> items[] = {{SA_DisplayID, display_modes::hombre_id(0, 1)},
                                             {SA_Width, 320},
                                             {SA_Height, 200},
                                             {SA_Depth, 16},
                                             {TAG_DONE, 0}};
        u32 at = tags;
        for (const auto& [tag, data] : items) {
            r.put32(at, tag);
            r.put32(at + 4, data);
            at += 8;
        }
        deep_screen = g_intuition.open_screen(0, tags);
        CHECK(deep_screen != 0);
        window = open_window(deep_screen, 20, 20);
        CHECK(g_graphics.deep(r.get32(rp(window) + rp_BitMap)) != nullptr);
    }
    ~DeepScene() { display_modes::configure_hombre(0, 0, 0); }
};

void a_locked_window_bitmap_holds_the_window() {
    DeepScene s;
    const u32 bitmap = s.r.get32(s.rp(s.window) + rp_BitMap);
    CHECK(lock_bitmap(bitmap) != 0);
    CHECK(!free_for_others(s, s.layer(s.window)));
    const u32 other = s.tasks.spawn([&] {
        call(intui(), intuition_lvo::MoveWindow,
             {{Reg::A0, s.window}, {Reg::D0, 10}, {Reg::D1, 0}});
    });
    CHECK(s.run(other));
    CHECK_EQ(s.left(s.window), 20u);
    unlock_bitmap(bitmap);
    g_intuition.run_input();
    CHECK_EQ(s.left(s.window), 30u);
    CHECK(free_for_others(s, s.layer(s.window)));
}

void a_locked_screen_bitmap_holds_back_composition() {
    DeepScene s;
    CHECK(g_intuition.start_input_task());
    const u32 bitmap = s.deep_screen + sc_BitMap;
    const u32 holder = s.tasks.spawn([&] {
        CHECK(lock_bitmap(bitmap) != 0);
        wait_go();
        unlock_bitmap(bitmap);
    });
    CHECK(s.run(holder));
    const std::vector<u8> before = s.bytes(bitmap);
    fill(s.rp(s.window), 1, 20, 20, 40, 40);
    CHECK(s.bytes(bitmap) == before);
    s.go(holder);
    (void)s.run(g_intuition.input_task());
    CHECK(s.bytes(bitmap) != before);
}

void a_poll_leaves_the_screen_the_interrupted_task_has_locked() {
    DeepScene s;
    CHECK(g_intuition.start_input_task());
    const u32 bitmap = s.deep_screen + sc_BitMap;
    std::vector<u8> before;
    const u32 holder = s.tasks.spawn([&] {
        CHECK(lock_bitmap(bitmap) != 0);
        before = s.bytes(bitmap);
        {
            // A poll runs as the task it interrupts.
            const SchedBusy busy(g_exec);
            fill(s.rp(s.window), 1, 20, 20, 40, 40);
        }
        CHECK(s.bytes(bitmap) == before);
        unlock_bitmap(bitmap);
    });
    CHECK(s.run(holder));
    (void)s.run(g_intuition.input_task());
    CHECK(s.bytes(bitmap) != before);
}

// --- the shell's window ---------------------------------------------------

void shell_output_to_a_locked_window_is_drawn_later() {
    Scene s(false);
    ShellWindow shell;
    CHECK(shell.open(s.r.m, g_exec, g_graphics, g_intuition, 0, 12, 200, 100));
    const u32 window = shell.window();
    const u32 holder = s.tasks.spawn([&] {
        lock_rom(s.layer(window));
        wait_go();
        unlock_rom(s.layer(window));
    });
    CHECK(s.run(holder));
    const std::vector<u8> before = s.pixels(window);
    {
        // As a key the poll takes reaches the shell.
        const SchedBusy busy(g_exec);
        shell.echo('A');
        shell.scroll_to_top();
        shell.refresh();
    }
    CHECK(s.pixels(window) == before);
    s.go(holder);
    shell.refresh();
    CHECK(s.pixels(window) != before);
    shell.close();
}

void shell_writes_wait_for_a_locked_window() {
    Scene s(false);
    ShellWindow shell;
    CHECK(shell.open(s.r.m, g_exec, g_graphics, g_intuition, 0, 12, 200, 100));
    const u32 window = shell.window();
    lock_rom(s.layer(window));
    const std::vector<u8> before = s.pixels(window);
    bool done = false;
    const u32 writer = s.tasks.spawn([&] {
        const u8 text[] = {'h', 'i'};
        shell.write(text, sizeof text);
        done = true;
    });
    CHECK(s.run(writer));
    CHECK(!done);
    CHECK(s.pixels(window) == before);
    unlock_rom(s.layer(window));
    CHECK(s.run(writer));
    CHECK(done);
    CHECK(s.pixels(window) != before);
    shell.close();
}

// A shell closed while a writer waits for its window goes without the writer,
// whichever of the two runs first once the window has gone.
void a_shell_closed_while_a_writer_waits_is_left_alone() {
    using Op = void (*)(ShellWindow&);
    constexpr Op kOps[] = {
        [](ShellWindow& w) {
            const u8 text[] = {'h', 'i'};
            w.write(text, sizeof text);
        },
        [](ShellWindow& w) { w.write_prompt_text("1> "); },
        [](ShellWindow& w) { w.begin_input(); },
        [](ShellWindow& w) { w.echo('a'); },
        [](ShellWindow& w) { w.erase_last(); },
        [](ShellWindow& w) { w.set_cursor_back(1); },
        [](ShellWindow& w) { w.end_line(); },
        [](ShellWindow& w) { w.print_line("gone"); },
    };
    for (const i8 priority : {i8{1}, i8{2}}) {
        for (const Op op : kOps) {
            Scene s(false);
            ShellWindow shell;
            CHECK(shell.open(s.r.m, g_exec, g_graphics, g_intuition, 0, 12, 200, 100));
            const u32 window = shell.window();
            lock_rom(s.layer(window));
            u32 closed = 0;
            bool done = false;
            const auto close = [&] {
                shell.close();
                ++closed;
            };
            const u32 closer = s.tasks.spawn(close);
            const u32 second = s.tasks.spawn(close);
            const u32 writer = s.tasks.spawn(
                [&] {
                    op(shell);
                    done = true;
                },
                priority);
            // The closer queues first; the others may run as it blocks.
            CHECK(s.run(closer));
            (void)s.run(writer);
            (void)s.run(second);
            CHECK(Tasks::waiting(closer) && Tasks::waiting(writer) && Tasks::waiting(second));
            CHECK(closed == 0 && !done);
            unlock_rom(s.layer(window));
            // The woken ones may have run already.
            (void)s.run(closer);
            (void)s.run(writer);
            (void)s.run(second);
            CHECK(closed == 2 && done);
            CHECK(!shell.is_open() && shell.idle());
            CHECK(!s.listed(window));
        }
    }
}

void a_shell_that_is_opening_refuses_a_second_open() {
    Scene s;
    ShellWindow shell;
    CHECK(shell.idle());
    lock_rom(s.layer(s.first));
    u32 first = 2;
    u32 second = 2;
    const auto open = [&](u32& result) {
        return [&] {
            result = shell.open(s.r.m, g_exec, g_graphics, g_intuition, 0, 12, 200, 100) ? 1 : 0;
        };
    };
    const u32 opener = s.tasks.spawn(open(first));
    CHECK(s.run(opener));
    CHECK_EQ(first, 2u);
    CHECK(!shell.idle());
    const u32 other = s.tasks.spawn(open(second));
    CHECK(s.run(other));
    CHECK_EQ(second, 0u);
    unlock_rom(s.layer(s.first));
    CHECK(s.run(opener));
    CHECK_EQ(first, 1u);
    CHECK(shell.is_open() && !shell.idle());
    shell.close();
    CHECK(shell.idle());
}

// --- waits of Hombre's own -----------------------------------------------

u32 pending_signals() {
    return call(execlib(), exec_lvo::SetSignal, {{Reg::D0, 0}, {Reg::D1, 0}});
}

// A Ctrl+C that is pending when a library waits for a lock is the program's:
// the call goes on once it has the lock, and the signal stays.
void a_lock_wait_leaves_a_pending_break_to_the_program() {
    Scene s;
    ShellWindow shell;
    CHECK(shell.open(s.r.m, g_exec, g_graphics, g_intuition, 0, 110, 200, 80));
    const u32 layers_held[] = {s.layer(s.first), s.layer(shell.window())};
    const u32 holder = s.tasks.spawn(
        [&] {
            for (const u32 layer : {layers_held[0], layers_held[1], layers_held[0]}) {
                lock_rom(layer);
                wait_go();
                unlock_rom(layer);
            }
        },
        -1);
    call(execlib(), exec_lvo::SetSignal,
         {{Reg::D0, SIGBREAKF_CTRL_C}, {Reg::D1, SIGBREAKF_CTRL_C}});
    const auto contended = [&](const std::function<void()>& blocked) {
        // The holder takes its next layer and waits, and lets it go only once
        // this task waits for it.
        (void)s.run(holder);
        CHECK(Tasks::waiting(holder));
        g_exec.signal_task(holder, kGo);
        blocked();
        CHECK_EQ(s.r.m.cpu.exit, ExitReason::None);
        CHECK((pending_signals() & SIGBREAKF_CTRL_C) != 0);
    };
    const std::vector<u8> drawing = s.pixels(s.first);
    contended([&] { fill(s.rp(s.first), 3); });
    CHECK(s.pixels(s.first) != drawing);
    const std::vector<u8> output = s.pixels(shell.window());
    contended([&] {
        const u8 text[] = {'h', 'i'};
        shell.write(text, sizeof text);
    });
    CHECK(s.pixels(shell.window()) != output);
    contended([&] {
        lock_rom(layers_held[0]);
        unlock_rom(layers_held[0]);
    });
    shell.close();
}

// Two tasks that take turns to hold a layer each, one of them at any time,
// as animations preempted while they draw do.
void lock_layers_gets_through_two_holders_that_take_turns() {
    Scene s;
    constexpr u32 kRounds = 50;
    u32 rounds = 0;
    u32 tasks[2]{};
    bool done = false;
    const auto lock_all = [&] {
        call(layers(), layers_lvo::LockLayers, {{Reg::A0, s.layer_info()}});
        done = true;
        call(layers(), layers_lvo::UnlockLayers, {{Reg::A0, s.layer_info()}});
    };
    const auto animate = [&](u32 own, u32 other) {
        return [&, own, other] {
            while (!done && rounds < kRounds) {
                ++rounds;
                lock_rom(own);
                if (other == 1 && rounds == 1) {
                    (void)g_exec.let_run(tasks[1]);
                    (void)g_exec.let_run(s.tasks.spawn(lock_all, 5));
                }
                (void)g_exec.let_run(tasks[other]);
                unlock_rom(own);
            }
        };
    };
    tasks[0] = s.tasks.spawn(animate(s.layer(s.first), 1));
    tasks[1] = s.tasks.spawn(animate(s.layer(s.second), 0));
    CHECK(s.run(tasks[0]));
    CHECK(done);
    CHECK(rounds < kRounds);
}

// What a set keeps while it waits goes to others once a holder of what it
// waits for cannot go on, whether that holder waits already or only later.
void a_set_gives_up_what_it_kept_once_a_holder_waits() {
    for (const bool waits_first : {true, false}) {
        Scene s;
        bool done = false;
        u32 set = 0;
        const auto lock_all = [&] {
            call(layers(), layers_lvo::LockLayers, {{Reg::A0, s.layer_info()}});
            done = true;
            call(layers(), layers_lvo::UnlockLayers, {{Reg::A0, s.layer_info()}});
        };
        const u32 holder = s.tasks.spawn([&] {
            lock_rom(s.layer(s.first));
            if (!waits_first) {
                set = s.tasks.spawn(lock_all, 5);
                CHECK(g_exec.let_run(set));
            }
            wait_go();
            unlock_rom(s.layer(s.first));
        });
        CHECK(s.run(holder));
        if (waits_first) {
            set = s.tasks.spawn(lock_all);
            CHECK(s.run(set));
        }
        CHECK(!done);
        CHECK(free_for_others(s, s.layer(s.second)));
        call(layers(), layers_lvo::LockLayerInfo, {{Reg::A0, s.layer_info()}});
        call(layers(), layers_lvo::UnlockLayerInfo, {{Reg::A0, s.layer_info()}});
        s.go(holder);
        (void)s.run(set);
        CHECK(done);
        CHECK(free_for_others(s, s.layer(s.first)));
        CHECK(free_for_others(s, s.layer(s.second)));
    }
}

// --- the order of changes -------------------------------------------------

void activate(u32 window) {
    call(intui(), intuition_lvo::ActivateWindow, {{Reg::A0, window}});
}

// A task that holds the layer until it is told to go.
u32 layer_holder(Scene& s, u32 layer) {
    const u32 holder = s.tasks.spawn([layer] {
        lock_rom(layer);
        wait_go();
        unlock_rom(layer);
    });
    CHECK(s.run(holder));
    return holder;
}

void an_activation_that_waits_gives_way_to_a_newer_one() {
    for (const bool newer_is_active : {false, true}) {
        Scene s;
        CHECK(g_intuition.start_input_task());
        if (newer_is_active) {
            activate(s.second);
        }
        const u32 holder = layer_holder(s, s.layer(s.first));
        activate(s.first);
        (void)s.run(g_intuition.input_task());
        CHECK(Tasks::waiting(g_intuition.input_task()));
        activate(s.second);
        s.go(holder);
        (void)s.run(g_intuition.input_task());
        CHECK_EQ(g_intuition.active_window(), s.second);
    }
}

void an_activating_open_replaces_a_queued_activation() {
    Scene s;
    const u32 other_screen = g_intuition.open_screen(kNewScreen, 0);
    CHECK(other_screen != 0);
    const u32 holder = layer_holder(s, s.layer(s.first));
    activate(s.first);
    const u32 opened = s.open_window(other_screen, 20, 20, WFLG_ACTIVATE);
    CHECK_EQ(g_intuition.active_window(), opened);
    s.go(holder);
    g_intuition.run_input();
    CHECK_EQ(g_intuition.active_window(), opened);
}

void opening_without_activation_leaves_the_active_window_alone() {
    Scene s;
    activate(s.first);
    const u32 other_screen = g_intuition.open_screen(kNewScreen, 0);
    CHECK(other_screen != 0);
    const u32 holder = layer_holder(s, s.layer(s.first));
    u32 opened = 0;
    const u32 opener =
        s.tasks.spawn([&] { opened = s.open_window(other_screen, 20, 20); });
    CHECK(s.run(opener));
    CHECK(opened != 0);
    s.go(holder);
}

void window_depth_changes_are_made_in_the_order_asked() {
    Scene s;
    const u32 third = s.open_window(s.screen, 60, 90);
    const auto to_front = [&](u32 window) {
        call(intui(), intuition_lvo::WindowToFront, {{Reg::A0, window}});
    };
    call(layers(), layers_lvo::LockLayerInfo, {{Reg::A0, s.layer_info()}});
    const u32 asker = s.tasks.spawn([&] { to_front(s.first); });
    CHECK(s.run(asker));
    call(layers(), layers_lvo::UnlockLayerInfo, {{Reg::A0, s.layer_info()}});
    CHECK_EQ(s.r.get32(s.screen + sc_FirstWindow), third);
    to_front(s.second);
    g_intuition.run_input();
    CHECK_EQ(s.r.get32(s.screen + sc_FirstWindow), s.second);
}

void screen_depth_changes_are_made_in_the_order_asked() {
    Scene s(false);
    const u32 other_screen = g_intuition.open_screen(kNewScreen, 0);
    CHECK_EQ(g_intuition.front_screen(), other_screen);
    const auto to_front = [&](u32 screen) {
        call(intui(), intuition_lvo::ScreenToFront, {{Reg::A0, screen}});
    };
    call(intui(), intuition_lvo::LockIBase);
    const u32 asker = s.tasks.spawn([&] { to_front(s.screen); });
    CHECK(s.run(asker));
    call(intui(), intuition_lvo::UnlockIBase);
    CHECK_EQ(g_intuition.front_screen(), other_screen);
    to_front(other_screen);
    g_intuition.run_input();
    CHECK_EQ(g_intuition.front_screen(), other_screen);
}

// --- the close of an orphaned public screen -------------------------------

void lock_list() { call(intui(), intuition_lvo::LockPubScreenList); }
void unlock_screen_list() { call(intui(), intuition_lvo::UnlockPubScreenList); }

// A public screen whose opener went while it was being visited: it closes
// when the visit ends.
u32 orphaned_public_screen(Scene& s) {
    CHECK(g_exec.add_timer_drop_hook(
        [](void*, u32 task) { g_intuition.reclaim_owned_by(task); }, nullptr));
    u32 orphan = 0;
    const u32 owner = s.tasks.spawn([&] {
        orphan = g_intuition.open_screen(kNewScreen, 0);
        g_intuition.set_default_screen(orphan);
        wait_go();
    });
    CHECK(s.run(owner));
    CHECK_EQ(lock_pub(), orphan);
    call(execlib(), exec_lvo::RemTask, {{Reg::A1, owner}});
    CHECK_EQ(g_intuition.front_screen(), orphan);
    return orphan;
}

void a_list_holder_that_wants_ibase_gets_it_while_the_screen_closes() {
    Scene s(false);
    const u32 orphan = orphaned_public_screen(s);
    CHECK(g_intuition.start_input_task());
    bool done = false;
    const u32 lister = s.tasks.spawn([&] {
        lock_list();
        unlock_pub(orphan);
        wait_go();
        call(intui(), intuition_lvo::LockIBase);
        done = true;
        call(intui(), intuition_lvo::UnlockIBase);
        unlock_screen_list();
    });
    CHECK(s.run(lister));
    (void)s.run(g_intuition.input_task());
    CHECK_EQ(g_intuition.front_screen(), orphan);
    s.go(lister);
    (void)s.run(g_intuition.input_task());
    CHECK(done);
    CHECK_EQ(g_intuition.front_screen(), s.screen);
}

void an_orphaned_screen_closes_with_the_last_window_on_it() {
    Scene s(false);
    const u32 orphan = orphaned_public_screen(s);
    const u32 window = s.open_window(orphan, 10, 20);
    unlock_pub(orphan);
    g_intuition.run_input();
    CHECK_EQ(g_intuition.front_screen(), orphan);
    g_intuition.close_window(window);
    g_intuition.run_input();
    CHECK_EQ(g_intuition.front_screen(), s.screen);
}

void a_close_that_cannot_have_the_list_stays_queued() {
    Scene s(false);
    const u32 orphan = orphaned_public_screen(s);
    // Without an input task the close the visit's end asks for waits.
    unlock_pub(orphan);
    const u32 lister = s.tasks.spawn([&] {
        lock_list();
        wait_go();
        unlock_screen_list();
    });
    CHECK(s.run(lister));
    {
        // As a poll takes input, where nothing waits.
        const SchedBusy busy(g_exec);
        g_intuition.run_input();
    }
    CHECK_EQ(g_intuition.front_screen(), orphan);
    s.go(lister);
    g_intuition.run_input();
    CHECK_EQ(g_intuition.front_screen(), s.screen);
}

// --- patched opens and the Workbench hook ---------------------------------

// Patches the Intuition function with 68000 code that jumps to the original.
void patch_through(Scene& s, u32 lvo) {
    const u32 code = g_exec.raw_alloc(8, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(code != 0);
    s.r.put16(code, 0x4EF9);  // JMP old.l
    const u32 old = call(execlib(), exec_lvo::SetFunction,
                         {{Reg::A1, intui()}, {Reg::A0, 0 - lvo}, {Reg::D0, code}});
    s.r.put32(code + 2, old);
    g_jit.flush();
}

// Hombre's own call of a patched open runs where nothing switches, so it has
// its locks before the patch runs.
void a_patched_open_waits_for_its_locks_before_the_patch() {
    Scene s;
    patch_through(s, intuition_lvo::OpenWindowTagList);
    patch_through(s, intuition_lvo::OpenScreenTagList);
    u32 opened = 0;
    bool done = false;
    lock_rom(s.layer(s.first));
    const u32 opener = s.tasks.spawn([&] {
        opened = g_intuition.open_window(kNewWindow, 0);
        done = true;
    });
    // The NewWindow of the last window opened is still there.
    CHECK(s.run(opener));
    CHECK(!done);
    unlock_rom(s.layer(s.first));
    (void)s.run(opener);
    CHECK(done);
    CHECK(opened != 0 && s.listed(opened));
    u32 screen = 0;
    done = false;
    call(intui(), intuition_lvo::LockIBase);
    const u32 screens = s.tasks.spawn([&] {
        screen = g_intuition.open_screen(kNewScreen, 0);
        done = true;
    });
    CHECK(s.run(screens));
    CHECK(!done);
    call(intui(), intuition_lvo::UnlockIBase);
    (void)s.run(screens);
    CHECK(done);
    CHECK(screen != 0);
}

void a_window_opened_beside_the_workbench_hook_is_its_openers() {
    Scene s(false);
    static u32 hooked;
    static Scene* scene;
    hooked = 0;
    scene = &s;
    g_intuition.set_workbench_hooks(
        {[](void*) { return true; },
         [](void*) {
             wait_go();
             hooked = scene->open_window(scene->screen, 10, 20);
         },
         nullptr});
    const u32 workbench = g_exec.this_task();
    CHECK_EQ(call(intui(), intuition_lvo::CloseWorkBench), 1u);
    const u32 reopener = s.tasks.spawn([&] {
        call(intui(), intuition_lvo::OpenWorkBench);
        wait_go();
    });
    CHECK(s.run(reopener));
    u32 beside = 0;
    const u32 other = s.tasks.spawn([&] {
        beside = s.open_window(s.screen, 150, 40);
        wait_go();
    });
    CHECK(s.run(other));
    CHECK_EQ(g_intuition.window_owner(beside), other);
    s.go(reopener);
    CHECK_EQ(g_intuition.window_owner(hooked), workbench);
    s.go(reopener);
    s.go(other);
}

struct Test {
    const char* name;
    void (*run)();
};

#define TEST(name) {#name, name}

constexpr Test kTests[] = {
    TEST(a_second_lock_layer_rom_waits),
    TEST(attempt_lock_layer_rom_fails_while_another_holds_it),
    TEST(lock_layer_and_lock_layer_rom_are_one_lock),
    TEST(unlocking_a_layer_another_holds_changes_nothing),
    TEST(drawing_into_a_locked_layer_waits),
    TEST(the_holder_draws_into_its_layer),
    TEST(other_layers_stay_open_to_drawing),
    TEST(lock_layer_info_keeps_a_second_one_out),
    TEST(lock_layers_holds_the_layer_info_and_every_layer),
    TEST(lock_layers_waits_without_deadlocking_a_holder),
    TEST(lock_layers_goes_on_without_a_layer_deleted_meanwhile),
    TEST(a_made_layer_locks_as_a_window_does),
    TEST(making_a_layer_waits_for_the_layer_info),
    TEST(deleting_a_layer_lets_its_waiters_go),
    TEST(install_clip_region_waits_for_the_layer),
    TEST(unlocking_a_deleted_layer_writes_nothing),
    TEST(a_removed_task_lets_go_of_its_locks),
    TEST(a_task_that_ends_lets_go_of_its_layer),
    TEST(a_waiter_behind_a_removed_holder_goes_on),
    TEST(a_program_that_ends_lets_go_of_what_it_still_holds),
    TEST(lock_ibase_keeps_a_second_one_out),
    TEST(window_changes_wait_for_lock_ibase),
    TEST(input_waits_for_lock_ibase),
    TEST(a_press_on_a_locked_window_hits_what_is_there_afterwards),
    TEST(the_newest_activation_wins),
    TEST(a_move_waits_for_a_locked_layer_without_holding_up_its_caller),
    TEST(the_input_task_moves_a_window_once_the_layers_are_free),
    TEST(a_holder_moves_its_own_window_at_once),
    TEST(window_depth_waits_for_the_layer_info),
    TEST(opening_a_window_waits_for_a_locked_layer),
    TEST(closing_a_window_waits_for_a_locked_layer),
    TEST(closing_a_window_wakes_those_waiting_for_its_layer),
    TEST(a_removed_tasks_window_closes_once_its_layers_are_free),
    TEST(window_titles_wait_for_the_layer),
    TEST(begin_refresh_locks_the_window_layer),
    TEST(obtain_gir_port_locks_the_gadgets_window),
    TEST(menus_wait_for_a_locked_layer),
    TEST(a_strip_change_waits_for_the_open_menus),
    TEST(a_strip_changes_at_once_while_no_menu_is_open),
    TEST(a_holder_of_lock_ibase_closes_the_menus_it_changes),
    TEST(open_menus_close_while_a_layer_holder_waits_for_them),
    TEST(closing_the_menus_window_lets_a_waiting_change_go),
    TEST(a_removed_task_stops_waiting_for_the_menus),
    TEST(a_locked_public_screen_does_not_close),
    TEST(close_workbench_refuses_with_visitors),
    TEST(the_public_screen_list_lock_keeps_others_out),
    TEST(a_removed_task_gives_up_its_visit),
    TEST(the_last_visitor_to_leave_signals_the_owner),
    TEST(a_public_task_without_a_signal_gets_none),
    TEST(a_task_that_goes_is_not_told_of_visitors),
    TEST(a_visitor_is_counted_once_the_list_is_free),
    TEST(a_name_taken_during_the_wait_for_the_list_is_refused),
    TEST(readers_share_the_dos_list_and_a_writer_waits),
    TEST(attempt_lock_dos_list_fails_while_another_writes),
    TEST(a_record_lock_waits_until_the_record_is_given_back),
    TEST(changes_to_the_dos_list_wait_for_its_lock),
    TEST(a_disk_change_waits_for_the_dos_list),
    TEST(a_poll_leaves_the_disk_the_interrupted_task_has_locked),
    TEST(a_late_assign_is_followed_unbound_while_the_list_is_held),
    TEST(a_locked_bitmap_keeps_others_out),
    TEST(a_bitmap_locked_by_picasso96_keeps_others_out),
    TEST(a_locked_window_bitmap_holds_the_window),
    TEST(a_locked_screen_bitmap_holds_back_composition),
    TEST(a_poll_leaves_the_screen_the_interrupted_task_has_locked),
    TEST(shell_output_to_a_locked_window_is_drawn_later),
    TEST(shell_writes_wait_for_a_locked_window),
    TEST(a_shell_closed_while_a_writer_waits_is_left_alone),
    TEST(a_shell_that_is_opening_refuses_a_second_open),
    TEST(a_lock_wait_leaves_a_pending_break_to_the_program),
    TEST(lock_layers_gets_through_two_holders_that_take_turns),
    TEST(a_set_gives_up_what_it_kept_once_a_holder_waits),
    TEST(an_activation_that_waits_gives_way_to_a_newer_one),
    TEST(an_activating_open_replaces_a_queued_activation),
    TEST(opening_without_activation_leaves_the_active_window_alone),
    TEST(window_depth_changes_are_made_in_the_order_asked),
    TEST(screen_depth_changes_are_made_in_the_order_asked),
    TEST(a_list_holder_that_wants_ibase_gets_it_while_the_screen_closes),
    TEST(an_orphaned_screen_closes_with_the_last_window_on_it),
    TEST(a_close_that_cannot_have_the_list_stays_queued),
    TEST(a_patched_open_waits_for_its_locks_before_the_patch),
    TEST(a_window_opened_beside_the_workbench_hook_is_its_openers),
};

#undef TEST

}  // namespace

int main(int argc, char** argv) {
    for (const Test& test : kTests) {
        if (argc > 1 && std::strstr(test.name, argv[1]) == nullptr) {
            continue;
        }
        test.run();
    }
    return check::finish("test_amiga_locks");
}
