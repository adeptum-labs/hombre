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

// exec on several processors, which are made of host stacks. In most tests
// one host thread runs them in turn, so that every order of events is the
// test's choice: a processor goes on only when a task of the test, a halt or a
// wait hands the thread to it. In the last ones each processor is a host
// thread of its own, and tasks move between the threads with their stacks.

#include "hardware/video_timing.hpp"
#include "libs/boopsi/native_class_lib.hpp"
#include "libs/dos/dos.hpp"
#include "libs/exec/exec.hpp"
#include "check.hpp"
#include "failing_memory.hpp"
#include "exec_rig.hpp"
#include "ofs_writer.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <functional>
#include <mutex>
#include <pthread.h>
#include <sanitizer/common_interface_defs.h>
#include <thread>
#include <ucontext.h>
#include <unistd.h>

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;
using namespace exec_rig;

namespace hombre {
struct ExecTest {
    static void release(Exec& e) { e.release_core(); }
    static bool acquire(Exec& e) { return e.acquire_core(); }
    static u32 call_depth(const Exec& e) { return e.call_depth_; }
    static u32 run_depth(const Exec& e, i32 slot) { return e.tasks_[slot].run_state.run_depth; }
    static bool rescue_pending(const Exec& e) { return e.rescue_ != 0; }
    static bool task_stop(const Exec& e, i32 slot) { return e.tasks_[slot].run_state.stop; }
    static u32 task_program(const Exec& e, i32 slot) { return e.tasks_[slot].program; }
    static bool program_alive(const Exec& e, u32 program) { return e.program_alive(program); }
    static bool task_detached(const Exec& e, i32 slot) { return e.tasks_[slot].detached; }
    // As a patch called from C++ outside any run holds switches off.
    static void hold_switches(Exec& e, u32 count) { e.switch_hold_ = count; }
    static void reap(Exec& e) { e.reap_removed(); }
    static void kick(Exec& e, u32 core) { e.kick_core(core); }
};
}  // namespace hombre

namespace {

// --- processors made of host stacks --------------------------------------

// As CHECK, from any host thread: nothing is counted.
#define HOST_CHECK(expr)                                  \
    do {                                                  \
        if (!(expr)) {                                    \
            check::fail(__FILE__, __LINE__, #expr);       \
        }                                                 \
    } while (false)

// A context for each task's slot, more than any test here makes, and one for
// each processor's own stack.
constexpr u32 kTaskContexts = 160;
// The most processors a test here has, more than a word of a set has bits.
constexpr u32 kMaxProcessors = 140;
constexpr u32 kContexts = kTaskContexts + kMaxProcessors;
constexpr usize kHostStackBytes = 256 * 1024;
constexpr u32 kNoContext = ~u32{0};
// The turns of a wait after which the processors are taken to be stuck.
constexpr u32 kStuck = 100000;

// The processor the calling host thread is.
thread_local u32 t_core = 0;

struct Context {
    ucontext_t uc{};
    std::vector<u8> stack;  // none for a host thread's own stack
    const void* bottom = nullptr;
    usize bytes = 0;
    void* fake_stack = nullptr;  // what the sanitizer keeps of it
    void (*entry)(u32 arg) = nullptr;
    u32 arg = 0;
};

// The context a new one starts in.
thread_local Context* t_starting = nullptr;

void begin_context() {
    __sanitizer_finish_switch_fiber(nullptr, nullptr, nullptr);
    Context& self = *t_starting;
    self.entry(self.arg);
    check::fail(__FILE__, __LINE__, "a context ran to its end");
}

// Saves the running stack in from and goes on on to's. Back once something
// goes on from again.
void jump(Context& from, Context& to) {
    t_starting = &to;
    __sanitizer_start_switch_fiber(&from.fake_stack, to.bottom, to.bytes);
    HOST_CHECK(swapcontext(&from.uc, &to.uc) == 0);
    __sanitizer_finish_switch_fiber(from.fake_stack, nullptr, nullptr);
}

void make_context(Context& c, void (*entry)(u32), u32 arg) {
    c.stack.assign(kHostStackBytes, 0);
    c.bottom = c.stack.data();
    c.bytes = c.stack.size();
    c.fake_stack = nullptr;
    c.entry = entry;
    c.arg = arg;
    HOST_CHECK(getcontext(&c.uc) == 0);
    c.uc.uc_stack.ss_sp = c.stack.data();
    c.uc.uc_stack.ss_size = c.stack.size();
    c.uc.uc_link = nullptr;
    makecontext(&c.uc, begin_context, 0);
}

// The bounds of the calling thread's own stack, for the context that is it.
void use_this_stack(Context& c) {
    pthread_attr_t attr;
    HOST_CHECK(pthread_getattr_np(pthread_self(), &attr) == 0);
    void* bottom = nullptr;
    size_t bytes = 0;
    HOST_CHECK(pthread_attr_getstack(&attr, &bottom, &bytes) == 0);
    pthread_attr_destroy(&attr);
    c.bottom = bottom;
    c.bytes = bytes;
}

void run_task_context(u32 id) { g_exec.task_main(id); }
void run_core_context(u32) { g_exec.enter_core(); }

// The processors and the host exec has them through. The boot task starts on
// processor 0, on the host thread's own stack.
class Processors {
public:
    explicit Processors(u32 processors) : count(processors) {
        HOST_CHECK(processors <= kMaxProcessors);
        t_core = 0;
        for (u32 core = 0; core < kMaxProcessors; ++core) {
            current_[core] = kNoContext;
            resumer_[core] = 0;
        }
        current_[0] = 0;
        use_this_stack(contexts_[0]);
    }

    virtual ~Processors() = default;
    Processors(const Processors&) = delete;
    Processors& operator=(const Processors&) = delete;

    virtual TaskHost host() {
        TaskHost h{create, switch_to, destroy, slice_over_of, poll,
                   nullptr, now,       this};
        h.lock = &lock;
        h.core = core_of;
        h.core_count = core_count_of;
        h.kick = kick;
        h.halt = halt;
        h.serialize = serialize;
        h.relax = relax;
        h.slow_tick = slow_tick;
        h.park = park;
        h.no_answer = no_answer;
        h.may_slow_first = may_slow_first;
        return h;
    }

    // From a task: processor d goes on until some processor hands the thread
    // back to this one, which holds the lock before and after. False if its
    // task was removed meanwhile.
    bool go(u32 d) {
        ExecTest::release(g_exec);
        run(d);
        return ExecTest::acquire(g_exec);
    }

    // As go, with the lock not held, as from a halt or a block under way. A
    // processor run for the first time takes the lock and a task.
    void run(u32 d) {
        const u32 from = t_core;
        if (d == from) {
            return;
        }
        resumer_[d] = from;
        if (current_[d] == kNoContext) {
            current_[d] = TaskHost::kCoreContext + d;
            make_context(context(current_[d]), run_core_context, d);
        }
        t_core = d;
        jump(context(current_[from]), context(current_[d]));
        CHECK_EQ(t_core, from);
    }

    // The context processor core runs, a task's slot or its own.
    u32 context_of(u32 core) const { return current_[core]; }

    u32 kicks_of(u32 core) const {
        return static_cast<u32>(std::count(kicks.begin(), kicks.end(), core));
    }

    bool was_destroyed(u32 id) const {
        return std::find(destroyed.begin(), destroyed.end(), id) != destroyed.end();
    }

    LibraryLock<> lock;
    const u32 count;
    std::vector<u32> kicks;      // the processors kicked, in order
    std::vector<u32> destroyed;  // the slots whose stacks were freed
    u32 polls[kMaxProcessors]{};
    u32 halts[kMaxProcessors]{};
    // Whether each processor's tick is slowed, how often it was, and how many
    // of its halts began so.
    bool slow[kMaxProcessors]{};
    u32 slowings[kMaxProcessors]{};
    u32 slow_halts[kMaxProcessors]{};
    bool halted[kMaxProcessors]{};
    // How often each processor halted for the lock, and whether it does now.
    u32 parks[kMaxProcessors]{};
    bool parked[kMaxProcessors]{};
    bool slice_ended[kMaxProcessors]{};
    bool input = false;  // whether input can come, as a halt answers
    // What the first processor's halt is told when it asks whether its tick
    // may come slow, and how often it was asked and what it heard.
    std::function<bool(bool)> may_slow;
    u32 slow_asks = 0;
    bool last_all_idle = false;
    u64 now_us = 0;
    // Run once, in the next halt before it looks at the kicks, in the next
    // halt for the lock before it looks whether it is still noted, in the
    // next poll, in the next serialization, which a processor does on its way
    // into new blocks, and in the next turn of a wait for another processor,
    // as an interrupt there would.
    std::function<void()> before_halt;
    std::function<void()> before_park;
    std::function<void()> on_poll;
    std::function<void()> on_serialize;
    std::function<void()> on_relax;
    // While not 0, a turn of such a wait moves the clock on by this much and
    // keeps the thread, so that no other processor goes on.
    u64 turn_us = 0;
    // While not 0, a halt ends at once but moves the clock on by this much,
    // as an interrupt there would.
    u64 halt_us = 0;
    // The processors named as not answering.
    std::vector<u32> unanswered;
    // The next halt ends at once, as by an interrupt.
    bool interrupted = false;

protected:
    // A halted processor hands the thread back to the one that ran it last,
    // until a processor runs it again, as an interrupt would.
    virtual bool halt_core(const u32* kicks, u32 seen) {
        const u32 me = t_core;
        HOST_CHECK(!lock.held_by(me));
        ++halts[me];
        slow_halts[me] += slow[me];
        if (before_halt) {
            std::exchange(before_halt, nullptr)();
        }
        if (halt_us != 0) {
            now_us += halt_us;
            return input;
        }
        if (*kicks == seen && !std::exchange(interrupted, false)) {
            halted[me] = true;
            run(back_from(me));
            halted[me] = false;
        }
        return input;
    }

    // As halt_core, for a processor that waits for the lock: it hands the
    // thread back while the lock has it noted.
    virtual void park_core(u32 me) {
        HOST_CHECK(!lock.held_by(me));
        HOST_CHECK(++spins_ < kStuck);
        ++parks[me];
        if (before_park) {
            std::exchange(before_park, nullptr)();
        }
        if (lock.noted(me)) {
            parked[me] = true;
            run(back_from(me));
            parked[me] = false;
        }
    }

    virtual u64 clock() { return now_us; }
    virtual void kicked(u32 core) { kicks.push_back(core); }
    virtual bool take_slice() { return std::exchange(slice_ended[t_core], false); }

    virtual void entering_new_code() {
        if (on_serialize) {
            std::exchange(on_serialize, nullptr)();
        }
    }

    virtual void wait_turn() {
        HOST_CHECK(++spins_ < kStuck);
        HOST_CHECK(!slow[t_core]);
        if (on_relax) {
            std::exchange(on_relax, nullptr)();
        }
        if (turn_us != 0) {
            now_us += turn_us;
            return;
        }
        run(back_from(t_core));
    }

    virtual void switched(u32) {}

    // The host context of a task's slot or of a processor's own stack.
    Context& context(u32 id) {
        HOST_CHECK(id < kTaskContexts || id - TaskHost::kCoreContext < kMaxProcessors);
        return contexts_[id < kTaskContexts ? id : kTaskContexts + id - TaskHost::kCoreContext];
    }

    Context contexts_[kContexts];
    u32 current_[kMaxProcessors];

private:
    static Processors& of(void* ctx) { return *static_cast<Processors*>(ctx); }

    // A task's context, or the one of processor 0's own stack.
    static bool create(void* ctx, u32 id) {
        HOST_CHECK(id < kTaskContexts || id == TaskHost::kCoreContext);
        make_context(of(ctx).context(id), run_task_context, id);
        return true;
    }

    static void switch_to(void* ctx, u32 from, u32 to) {
        Processors& p = of(ctx);
        const u32 me = t_core;
        HOST_CHECK(p.current_[me] == from);
        HOST_CHECK(!p.slow[me]);
        // Never onto a stack another processor runs or stands on.
        for (u32 core = 0; core < kMaxProcessors; ++core) {
            HOST_CHECK(core == me || p.current_[core] != to);
        }
        HOST_CHECK(to >= TaskHost::kCoreContext || !p.context(to).stack.empty() || to == 0);
        p.current_[me] = to;
        p.switched(to);
        jump(p.context(from), p.context(to));
    }

    static void destroy(void* ctx, u32 id) {
        Processors& p = of(ctx);
        HOST_CHECK(id != 0 && id < kTaskContexts);
        for (u32 core = 0; core < kMaxProcessors; ++core) {
            HOST_CHECK(p.current_[core] != id);
        }
        p.context(id).stack = std::vector<u8>();
        p.destroyed.push_back(id);
    }

    static bool slice_over_of(void* ctx) { return of(ctx).take_slice(); }
    static void poll(void* ctx) {
        Processors& p = of(ctx);
        // Polls without end are a processor that never halts.
        HOST_CHECK(++p.polls[t_core] < kStuck);
        HOST_CHECK(!p.slow[t_core]);
        if (p.on_poll) {
            std::exchange(p.on_poll, nullptr)();
        }
    }
    static u64 now(void* ctx) { return of(ctx).clock(); }
    static u32 core_of(void*) { return t_core; }
    static u32 core_count_of(void* ctx) { return of(ctx).count; }
    static void kick(void* ctx, u32 core) { of(ctx).kicked(core); }
    static bool halt(void* ctx, const u32* kicks, u32 seen) {
        return of(ctx).halt_core(kicks, seen);
    }
    static void serialize(void* ctx) { of(ctx).entering_new_code(); }
    static void relax(void* ctx) { of(ctx).wait_turn(); }
    // The report lets the processors go on.
    static void no_answer(void* ctx, const CoreSet& cores) {
        cores.for_each([&](u32 core) { of(ctx).unanswered.push_back(core); });
        of(ctx).turn_us = 0;
    }
    static void park(void* ctx, u32 core) {
        HOST_CHECK(core == t_core);
        HOST_CHECK(!of(ctx).slow[core]);
        of(ctx).park_core(core);
    }
    static bool may_slow_first(void* ctx, bool all_idle) {
        Processors& p = of(ctx);
        HOST_CHECK(t_core == 0);
        HOST_CHECK(p.lock.held_by(t_core));
        ++p.slow_asks;
        p.last_all_idle = all_idle;
        return p.may_slow ? p.may_slow(all_idle) : false;
    }
    // Changed only without the lock, and only to the other rate. A processor
    // that is slowed goes to nothing but its halt.
    static void slow_tick(void* ctx, bool slow) {
        Processors& p = of(ctx);
        const u32 me = t_core;
        HOST_CHECK(!p.lock.held_by(me));
        HOST_CHECK(p.slow[me] != slow);
        p.slow[me] = slow;
        p.slowings[me] += slow;
    }

    // Where a processor that waits hands the thread: to the one that ran it
    // last, or processor 1 for processor 0 before any did.
    u32 back_from(u32 core) const {
        return resumer_[core] != core ? resumer_[core] : core == 0 ? 1 : 0;
    }

    u32 resumer_[kMaxProcessors];
    u32 spins_ = 0;
};

// A machine with one processor, whose tasks take turns on stacks of their own.
class OneProcessor : public Processors {
public:
    explicit OneProcessor(u32) : Processors(1) {}

    TaskHost host() override {
        TaskHost h = Processors::host();
        h.lock = nullptr;
        return h;
    }
};

// Processors that are host threads, the tasks' stacks moving between them. A
// halted one wakes only when it is kicked, and one halted for the lock only
// when it is kicked after the lock named it, so that a lost wake leaves the
// test stuck, which the watchdog ends; a tick ends each processor's slice now
// and then.
class ThreadProcessors : public Processors {
public:
    explicit ThreadProcessors(u32 processors) : Processors(processors) {
        for (u32& core : last_core_) {
            core = kNoContext;
        }
    }

    // Runs scenario as the boot task on processor 0 and the other processors,
    // until it calls finish.
    void run_threads(std::function<void()>& scenario) {
        make_context(contexts_[0], run_scenario, 0);
        scenario_ = &scenario;
        use_this_stack(native_[0]);
        for (u32 core = 1; core < count; ++core) {
            current_[core] = TaskHost::kCoreContext + core;
        }
        std::thread ticker([this] { tick(); });
        std::vector<std::thread> others;
        for (u32 core = 1; core < count; ++core) {
            others.emplace_back([this, core] {
                t_core = core;
                use_this_stack(native_[core]);
                make_context(context(current_[core]), run_core_context, core);
                jump(native_[core], context(current_[core]));
            });
        }
        jump(native_[0], contexts_[0]);
        for (std::thread& t : others) {
            t.join();
        }
        ticker.join();
    }

    // From the boot task, the only task left: every processor stops.
    [[noreturn]] void finish() {
        ExecTest::release(g_exec);
        done_ = true;
        for (u32 core = 0; core < count; ++core) {
            kicked(core);
        }
        leave();
    }

    // How often a task went on on another thread than it last ran on.
    u32 moves() const { return moves_; }

    // How often a processor halted for the lock.
    u32 lock_halts() const { return lock_halts_; }

protected:
    bool halt_core(const u32* kicks, u32 seen) override {
        sleep_until(t_core,
                    [&] { return __atomic_load_n(kicks, __ATOMIC_ACQUIRE) != seen; });
        return false;
    }

    void park_core(u32 me) override {
        ++lock_halts_;
        sleep_until(me, [&] { return !lock.noted(me); });
    }

    u64 clock() override {
        const auto since = std::chrono::steady_clock::now().time_since_epoch();
        return static_cast<u64>(
            std::chrono::duration_cast<std::chrono::microseconds>(since).count());
    }

    void kicked(u32 core) override {
        { const std::lock_guard held(mutex_[core]); }
        woken_[core].notify_all();
    }

    bool take_slice() override { return slice_[t_core].exchange(false); }
    void entering_new_code() override {}
    void wait_turn() override { std::this_thread::yield(); }

    // Under the lock, as every switch is.
    void switched(u32 to) override {
        if (to < kTaskContexts) {
            moves_ += last_core_[to] != kNoContext && last_core_[to] != t_core;
            last_core_[to] = t_core;
        }
    }

private:
    static void run_scenario(u32) {
        (*scenario_)();
        check::fail(__FILE__, __LINE__, "the scenario came back");
    }

    // Sleeps until a kick finds due true, or leaves for good once the test
    // is done.
    template <typename Due>
    void sleep_until(u32 me, Due due) {
        HOST_CHECK(!lock.held_by(me));
        std::unique_lock held(mutex_[me]);
        woken_[me].wait(held, [&] { return done_ || due(); });
        if (done_) {
            held.unlock();
            leave();
        }
    }

    // Back to the thread's own stack, for good.
    [[noreturn]] void leave() {
        jump(context(current_[t_core]), native_[t_core]);
        check::fail(__FILE__, __LINE__, "a processor that stopped went on");
    }

    void tick() {
        while (!done_) {
            std::this_thread::sleep_for(std::chrono::microseconds(500));
            for (u32 core = 0; core < count; ++core) {
                slice_[core] = true;
                g_jit.request_resched(core);
            }
        }
    }

    static inline std::function<void()>* scenario_ = nullptr;
    Context native_[kMaxProcessors];
    std::mutex mutex_[kMaxProcessors];
    std::condition_variable woken_[kMaxProcessors];
    std::atomic<bool> slice_[kMaxProcessors]{};
    std::atomic<bool> done_{false};
    std::atomic<u32> lock_halts_{0};
    u32 last_core_[kTaskContexts];
    u32 moves_ = 0;
};

struct HostInstalled {
    explicit HostInstalled(Processors& p) { g_exec.set_task_host(p.host()); }
};

// exec on several processors with the boot task, at kData, on processor 0.
template <typename Cores>
struct RigOn {
    explicit RigOn(u32 count = 2, CpuModel model = CpuModel::M68000)
        : cores(count), installed(cores), r(kFreeStart, model) {
        for (u32 i = 0; i < TC_SIZE; ++i) {
            r.put8(kData + i, 0);
        }
        r.put8(kData + LN_TYPE, NT_TASK);
        r.put32(kData + TC_SIGALLOC, 0x0000FFFF);
        g_exec.set_this_task(kData);
    }

    Cores cores;
    HostInstalled installed;
    Rig r;
    const u32 boot = kData;
};

using CoresRig = RigOn<Processors>;

// --- tasks of the test ----------------------------------------------------

constexpr u32 kTaskStack = 4096;

// A Task with a 68000 stack of its own, not yet added.
u32 new_task(Rig& r, const char* name, i8 pri) {
    const u32 task = g_exec.raw_alloc(TC_SIZE, MEMF_PUBLIC | MEMF_CLEAR);
    const u32 stack = g_exec.raw_alloc(kTaskStack, MEMF_PUBLIC | MEMF_CLEAR);
    const u32 at = g_exec.raw_alloc(32, MEMF_PUBLIC);
    CHECK(task != 0 && stack != 0 && at != 0);
    r.put8(task + LN_TYPE, NT_TASK);
    r.put8(task + LN_PRI, static_cast<u8>(pri));
    r.put32(task + LN_NAME, r.str(at, name));
    r.put32(task + TC_SPLOWER, stack);
    r.put32(task + TC_SPUPPER, stack + kTaskStack);
    r.put32(task + TC_SPREG, stack + kTaskStack);
    return task;
}

using Body = std::function<void()>;

void run_body(void* arg) { (*static_cast<Body*>(arg))(); }

// A task that runs body, which must live as long as the task.
u32 start_native(Rig& r, const char* name, Body& body, i8 pri = 0) {
    const u32 task = new_task(r, name, pri);
    CHECK_EQ(g_exec.spawn_native(task, run_body, &body, pri, false), task);
    return task;
}

i32 slot_of(u32 task) { return g_exec.scheduler().find(task); }

const Scheduler::Slot& slot(i32 id) { return g_exec.scheduler().slot(static_cast<u32>(id)); }

// FindTask(0) by the running task's 68000 code.
u32 find_task(Rig& r) {
    r.cpu().a[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::FindTask), ExitReason::Halt);
    return r.cpu().d[0];
}

// A byte or long of ExecBase as the running task's 68000 code reads it.
u32 read_exec_base(Rig& r, u32 offset, bool byte) {
    // MOVE.B/L offset(A6),D0 ; JMP $400.w
    r.code(kSub, {static_cast<u16>(byte ? 0x102E : 0x202E), static_cast<u16>(offset), 0x4EF8,
                  0x0400});
    g_jit.flush();
    r.cpu().a[6] = r.base();
    r.cpu().d[0] = 0;
    CHECK_EQ(r.go(kSub), ExitReason::Halt);
    return r.cpu().d[0];
}

ExitReason wait_signals(Rig& r, u32 mask) {
    r.cpu().d[0] = mask;
    return r.exec(exec_lvo::Wait);
}

// Whether processor core is the owner, as it is under Forbid or Disable.
bool owner(const CoresRig& m, u32 core) { return m.cores.lock.owned_by(core); }

bool nobody_owns(const CoresRig& m) { return m.cores.lock.owner() == LibraryLock<>::kNobody; }

// Calls the exec function at lvo from C++, with the registers of d0 and a1.
u32 from_cpp(u32 lvo, u32 d0 = 0, u32 a1 = 0) {
    LibraryCall args;
    args.d[0] = d0;
    args.a[1] = a1;
    u32 result = 0;
    CHECK(g_exec.call_library(g_exec.exec_base(), lvo, args, result));
    return result;
}

// Whether the lock, free, would let processor core in.
bool lets_in(CoresRig& m, u32 core) {
    ExecTest::release(g_exec);
    const bool taken = m.cores.lock.try_lock(core);
    if (taken) {
        m.cores.lock.unlock();
    }
    CHECK(ExecTest::acquire(g_exec));
    return taken;
}

// A 68000 task of priority pri that runs code, added with AddTask.
u32 start_code(Rig& r, const char* name, u32 code, i8 pri = 0) {
    const u32 task = new_task(r, name, pri);
    CHECK_EQ(g_exec.spawn(task, code, 0, false), task);
    return task;
}

// Code that adds one to the long at counter until it reaches last, then
// returns, ending its task.
void count_to(Rig& r, u32 at, u32 counter, u32 last) {
    r.code(at, {0x52B9, static_cast<u16>(counter >> 16), static_cast<u16>(counter),  // ADDQ.L #1
                0x0CB9, static_cast<u16>(last >> 16), static_cast<u16>(last),        // CMPI.L
                static_cast<u16>(counter >> 16), static_cast<u16>(counter),
                0x66EE,   // BNE.S the start
                0x4E75});  // RTS
    r.put32(counter, 0);
    g_jit.flush();
}

// How often the task is on the guest's list.
u32 times_listed(Rig& r, u32 list, u32 task) {
    const std::vector<u32> tasks = r.walk(r.base() + list);
    return static_cast<u32>(std::count(tasks.begin(), tasks.end(), task));
}

bool on_list(Rig& r, u32 list, u32 task) { return times_listed(r, list, task) != 0; }

// FindTask(name) by the running task's 68000 code.
u32 find_named(Rig& r, const char* name) {
    r.cpu().a[1] = r.str(kData + 0x580, name);
    CHECK_EQ(r.exec(exec_lvo::FindTask), ExitReason::Halt);
    return r.cpu().d[0];
}

// A free block of the scheduler's own program for the task, as dos makes one
// for a command.
u32 program_of(u32 task) {
    CHECK(g_exec.begin_program(task, 0x1000 >> 2, true) != 0);
    return ExecTest::task_program(g_exec, slot_of(task));
}

// Two blocks of AllocEntry on the task's tc_MemEntry, which RemTask frees.
void own_memory(Rig& r, u32 task) {
    const u32 list = g_exec.raw_alloc(ML_ME + ME_SIZE * 2, MEMF_PUBLIC | MEMF_CLEAR);
    r.put16(list + ML_NUMENTRIES, 2);
    r.put32(list + ML_ME, MEMF_PUBLIC);
    r.put32(list + ML_ME + ME_LENGTH, 256);
    r.put32(list + ML_ME + ME_SIZE, MEMF_PUBLIC);
    r.put32(list + ML_ME + ME_SIZE + ME_LENGTH, 512);
    const u32 entries = g_exec.alloc_entry(list);
    CHECK(entries != 0 && (entries & 0x80000000u) == 0);
    g_exec.raw_free(list, ML_ME + ME_SIZE * 2);
    r.put32(task + kTaskMemEntry + LH_HEAD, entries);
    r.put32(task + kTaskMemEntry + LH_TAIL, 0);
    r.put32(task + kTaskMemEntry + LH_TAILPRED, entries);
    r.put32(entries + LN_SUCC, task + kTaskMemEntry + LH_TAIL);
    r.put32(entries + LN_PRED, task + kTaskMemEntry);
}

// --- the tests ------------------------------------------------------------

// A host of several processors leaves processor 0 the lock after init, and
// exec refuses one that lacks a service or cannot make processor 0 a stack of
// its own, and an init on another processor.
void init_leaves_the_first_processor_the_lock() {
    CoresRig m;
    CHECK(m.cores.lock.held_by(0));
    CHECK_EQ(m.cores.lock.owner(), LibraryLock<>::kNobody);
    CHECK_EQ(find_task(m.r), m.boot);

    TaskHost partial = m.cores.host();
    partial.halt = nullptr;
    g_exec.set_task_host(partial);
    CHECK(!g_exec.init(m.r.m, kFreeStart, kTestChipEnd, kTestGuestBytes));
    partial = m.cores.host();
    partial.create = [](void*, u32) { return false; };  // no stack for its own
    g_exec.set_task_host(partial);
    CHECK(!g_exec.init(m.r.m, kFreeStart, kTestChipEnd, kTestGuestBytes));
    partial = m.cores.host();
    partial.relax = nullptr;
    g_exec.set_task_host(partial);
    CHECK(!g_exec.init(m.r.m, kFreeStart, kTestChipEnd, kTestGuestBytes));
    t_core = 1;
    g_exec.set_task_host(m.cores.host());
    CHECK(!g_exec.init(m.r.m, kFreeStart, kTestChipEnd, kTestGuestBytes));
    t_core = 0;
}

// A task keeps its registers, nest counts, call depth, ThisTask and
// FindTask while the processors take turns, also when it moves to another.
// Blocking under Forbid gives ownership up and takes it back.
void each_processor_keeps_its_tasks_state() {
    CoresRig m;
    Rig& r = m.r;
    u32 a_task = 0;
    bool done = false;
    Body a_body = [&] {
        // On processor 0, which the boot task left.
        CHECK_EQ(find_task(r), a_task);
        CHECK_EQ(read_exec_base(r, ThisTask, false), a_task);
        CHECK(m.cores.go(1));  // processor 1 takes the boot task
        CHECK_EQ(find_task(r), a_task);
        CHECK_EQ(read_exec_base(r, ThisTask, false), a_task);
        CHECK_EQ(ExecTest::call_depth(g_exec), 0u);
        CHECK(g_exec.enter_nested_run());
        CHECK(g_exec.enter_nested_run());
        r.cpu().d[7] = 0xA0A0A0A0;
        CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
        CHECK(owner(m, 0));
        CHECK_EQ(wait_signals(r, 0x10000), ExitReason::Halt);
        // Woken, and under Forbid again.
        CHECK_EQ(r.cpu().d[0], 0x10000u);
        CHECK(owner(m, 0));
        CHECK_EQ(read_exec_base(r, TDNestCnt, true), 0u);
        CHECK_EQ(ExecTest::call_depth(g_exec), 2u);
        CHECK_EQ(r.cpu().d[7], 0xA0A0A0A0u);
        CHECK_EQ(find_task(r), a_task);
        CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);
        CHECK(!owner(m, 0));
        g_exec.leave_nested_run();
        g_exec.leave_nested_run();
        done = true;
    };
    a_task = start_native(r, "a", a_body);
    CHECK(g_exec.yield_in_native());
    // The boot task, now on processor 1.
    CHECK_EQ(m.cores.context_of(1), 0u);
    CHECK_EQ(find_task(r), m.boot);
    CHECK_EQ(read_exec_base(r, ThisTask, false), m.boot);
    CHECK_EQ(read_exec_base(r, TDNestCnt, true), 0xFFu);
    CHECK_EQ(ExecTest::call_depth(g_exec), 0u);
    CHECK(g_exec.enter_nested_run());
    r.cpu().d[7] = 0xB0B0B0B0;
    CHECK(m.cores.go(0));
    // The task of processor 0 waits under Forbid and its processor halts.
    CHECK(m.cores.halted[0]);
    CHECK_EQ(m.cores.lock.owner(), LibraryLock<>::kNobody);
    CHECK_EQ(find_task(r), m.boot);
    CHECK_EQ(read_exec_base(r, TDNestCnt, true), 0xFFu);
    CHECK_EQ(ExecTest::call_depth(g_exec), 1u);
    CHECK_EQ(r.cpu().d[7], 0xB0B0B0B0u);
    const i32 a_slot = slot_of(a_task);
    CHECK_EQ(slot(a_slot).state, TaskState::Waiting);
    CHECK_EQ(slot(a_slot).stack_core, 0);
    const u32 kicks = m.cores.kicks_of(0);
    g_exec.signal_task(a_task, 0x10000);
    CHECK_EQ(m.cores.kicks_of(0), kicks + 1);
    CHECK(m.cores.go(0));
    CHECK(done);
    // The ended task's processor halts on a stack of its own.
    CHECK(m.cores.halted[0]);
    CHECK_EQ(slot(a_slot).state, TaskState::Free);
    CHECK(m.cores.was_destroyed(static_cast<u32>(a_slot)));
    CHECK_EQ(find_task(r), m.boot);
    g_exec.leave_nested_run();
}

// Forbid and Disable make the processor the one owner: no other takes the
// lock, and Permit and Enable end it only when neither holds.
void forbid_and_disable_keep_the_other_processors_out() {
    CoresRig m;
    Rig& r = m.r;
    const auto others_out = [&] {
        ExecTest::release(g_exec);
        const bool taken = m.cores.lock.try_lock(1);
        if (taken) {
            m.cores.lock.unlock();
        }
        CHECK(ExecTest::acquire(g_exec));
        return !taken;
    };
    CHECK(!others_out());
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    CHECK(owner(m, 0));
    CHECK(others_out());
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);
    CHECK(others_out());
    CHECK_EQ(r.exec(exec_lvo::Disable), ExitReason::Halt);
    CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);
    CHECK(others_out());
    CHECK_EQ(r.exec(exec_lvo::Enable), ExitReason::Halt);
    CHECK(!owner(m, 0));
    CHECK(!others_out());
}

// The inline FORBID, PERMIT, DISABLE and ENABLE of programs take effect
// before their next instruction.
void inline_nest_counts_take_effect_at_once() {
    CoresRig m;
    Rig& r = m.r;
    struct Probe {
        CoresRig* m;
        std::vector<bool> owned;
    } probe{&m, {}};
    const u16 id = g_jit.add_native(
        [](void* ctx, Machine&) {
            Probe& p = *static_cast<Probe*>(ctx);
            p.owned.push_back(owner(*p.m, 0));
        },
        &probe, "probe");
    const u16 call = static_cast<u16>(0xA000 | id);
    r.code(kSub, {0x522E, TDNestCnt, call,   // ADDQ.B #1,TDNestCnt(A6)
                  0x532E, TDNestCnt, call,   // SUBQ.B #1,TDNestCnt(A6)
                  0x522E, IDNestCnt, call,   // ADDQ.B #1,IDNestCnt(A6)
                  0x532E, IDNestCnt, call,   // SUBQ.B #1,IDNestCnt(A6)
                  0x4EF8, 0x0400});
    g_jit.flush();
    r.cpu().a[6] = r.base();
    CHECK_EQ(r.go(kSub), ExitReason::Halt);
    CHECK((probe.owned == std::vector<bool>{true, false, true, false}));
    CHECK(!owner(m, 0));

    // In code C++ calls, where no block ends in the preempt hook.
    const u16 nested = g_jit.add_native(
        [](void*, Machine&) { CHECK(g_jit.call_guest(kSub + 0x100, 100) == ExitReason::Returned); },
        nullptr, "nested");
    r.code(kSub + 0x80, {static_cast<u16>(0xA000 | nested), 0x4EF8, 0x0400});
    r.code(kSub + 0x100, {0x522E, TDNestCnt, call, 0x532E, TDNestCnt, call, 0x4E75});
    g_jit.flush();
    probe.owned.clear();
    r.cpu().a[6] = r.base();
    CHECK_EQ(r.go(kSub + 0x80), ExitReason::Halt);
    CHECK((probe.owned == std::vector<bool>{true, false}));
}

// Called from C++, with no block after them, Forbid and Permit take effect at
// once, as does a Wait under Forbid taking it back.
void forbid_called_from_c_plus_plus_takes_effect_at_once() {
    CoresRig m;
    from_cpp(exec_lvo::Forbid);
    CHECK(owner(m, 0));
    from_cpp(exec_lvo::Permit);
    CHECK(nobody_owns(m));
    from_cpp(exec_lvo::Forbid);
    m.cores.input = true;
    m.cores.before_halt = [&] {
        CHECK(nobody_owns(m));
        t_core = 1;
        (void)ExecTest::acquire(g_exec);  // a processor without a task
        g_exec.signal_task(m.boot, SIGBREAKF_CTRL_C);
        ExecTest::release(g_exec);
        t_core = 0;
    };
    CHECK_EQ(from_cpp(exec_lvo::Wait, SIGBREAKF_CTRL_C), SIGBREAKF_CTRL_C);
    CHECK(owner(m, 0));
    from_cpp(exec_lvo::Permit);
}

// A switch to another task under Forbid, as to input.device while the boot
// task waits for a key, gives it up, whether the task is new or goes on.
void a_switch_to_another_task_gives_forbid_up() {
    CoresRig m;
    Rig& r = m.r;
    u32 looked = 0;
    Body w_body = [&] {
        CHECK(nobody_owns(m));
        ++looked;
        CHECK(g_exec.yield_in_native());
        CHECK(nobody_owns(m));
        ++looked;
    };
    const u32 w_task = start_native(r, "w", w_body);
    from_cpp(exec_lvo::Forbid);
    CHECK(g_exec.let_run(w_task));
    CHECK(owner(m, 0));
    CHECK(g_exec.let_run(w_task));
    CHECK(owner(m, 0));
    CHECK_EQ(looked, 2u);
    from_cpp(exec_lvo::Permit);
}

// A task that ends or faults under Forbid keeps no one out afterwards.
void a_task_that_ends_under_forbid_lets_the_others_in() {
    CoresRig m;
    Rig& r = m.r;
    // MOVEA.L 4.W,A6 ; JSR -Forbid(A6) ; ILLEGAL or RTS, and the inline
    // FORBID: ADDQ.B #1,TDNestCnt(A6)
    r.code(kSub, {0x2C78, 0x0004, 0x4EAE, disp(exec_lvo::Forbid), 0x4AFC});
    r.code(kSub + 0x100, {0x2C78, 0x0004, 0x4EAE, disp(exec_lvo::Forbid), 0x4E75});
    r.code(kSub + 0x200, {0x2C78, 0x0004, 0x522E, TDNestCnt, 0x4E75});
    g_jit.flush();
    for (const u32 code : {kSub, kSub + 0x100, kSub + 0x200}) {
        const u32 task = start_code(r, "ends", code);
        CHECK(g_exec.yield_in_native());  // runs the task to its end
        CHECK_EQ(g_exec.scheduler().find(task), -1);
        CHECK_EQ(m.cores.lock.owner(), LibraryLock<>::kNobody);
        CHECK(lets_in(m, 1));
    }
}

// The inline FORBID, as the library call, is given up while the task waits.
void a_wait_after_an_inline_forbid_lets_the_others_in() {
    CoresRig m;
    Rig& r = m.r;
    constexpr u32 kSignals = 0x10000;
    // MOVEA.L 4.W,A6 ; ADDQ.B #1,TDNestCnt(A6) ; MOVE.L #kSignals,D0 ;
    // JSR -Wait(A6) ; SUBQ.B #1,TDNestCnt(A6) ; RTS
    r.code(kSub, {0x2C78, 0x0004, 0x522E, TDNestCnt, 0x203C, kSignals >> 16, 0x0000, 0x4EAE,
                  disp(exec_lvo::Wait), 0x532E, TDNestCnt, 0x4E75});
    g_jit.flush();
    m.cores.input = true;
    const u32 task = start_code(r, "forbids", kSub);
    CHECK(g_exec.yield_in_native());  // it forbids and waits; back to boot
    CHECK_EQ(slot(slot_of(task)).state, TaskState::Waiting);
    CHECK_EQ(m.cores.lock.owner(), LibraryLock<>::kNobody);
    CHECK(lets_in(m, 1));
    g_exec.signal_task(task, kSignals);
    CHECK(g_exec.yield_in_native());  // it goes on, forbidding, to its end
    CHECK_EQ(g_exec.scheduler().find(task), -1);
    CHECK(lets_in(m, 1));
}

// A task that sends a message to a PA_SOFTINT port with interrupts off and
// then waits leaves no code of its own to run the software interrupt; the
// vertical blank task runs it.
void a_software_interrupt_queued_under_disable_runs_while_its_task_waits() {
    CoresRig m;
    Rig& r = m.r;
    constexpr u32 kSignals = 0x10000;
    const u32 node = g_exec.raw_alloc(22, MEMF_PUBLIC | MEMF_CLEAR);  // an Interrupt
    const u32 msg = g_exec.raw_alloc(MN_SIZE, MEMF_PUBLIC | MEMF_CLEAR);
    const u32 count = g_exec.raw_alloc(4, MEMF_PUBLIC | MEMF_CLEAR);
    const u32 port = g_exec.create_port();
    CHECK(node != 0 && msg != 0 && count != 0 && port != 0);
    r.put8(port + mp_Flags, PA_SOFTINT);
    r.put32(port + mp_SigTask, node);
    r.put8(node + LN_TYPE, NT_INTERRUPT);
    r.put32(node + 14, count);  // is_Data
    r.put32(node + 18, kSub + 0x100);  // is_Code
    // ADDQ.L #1,(A1) ; RTS
    r.code(kSub + 0x100, {0x5291, 0x4E75});
    // MOVEA.L 4.W,A6 ; JSR -Disable(A6) ; LEA port.l,A0 ; LEA msg.l,A1 ;
    // JSR -PutMsg(A6) ; MOVE.L #kSignals,D0 ; JSR -Wait(A6) ;
    // JSR -Enable(A6) ; RTS
    r.code(kSub, {0x2C78, 0x0004, 0x4EAE, disp(exec_lvo::Disable), 0x41F9,
                  static_cast<u16>(port >> 16), static_cast<u16>(port), 0x43F9,
                  static_cast<u16>(msg >> 16), static_cast<u16>(msg), 0x4EAE,
                  disp(exec_lvo::PutMsg), 0x203C, kSignals >> 16, 0x0000, 0x4EAE,
                  disp(exec_lvo::Wait), 0x4EAE, disp(exec_lvo::Enable), 0x4E75});
    g_jit.flush();
    m.cores.input = true;
    const u32 task = start_code(r, "softint", kSub);
    CHECK(g_exec.yield_in_native());
    CHECK_EQ(slot(slot_of(task)).state, TaskState::Waiting);
    CHECK_EQ(r.get32(count), 1u);
    CHECK_EQ(r.get8(node + LN_TYPE), NT_INTERRUPT);
    g_exec.signal_task(task, kSignals);
    CHECK(g_exec.yield_in_native());
    CHECK_EQ(g_exec.scheduler().find(task), -1);
    CHECK_EQ(r.get32(count), 1u);
}

// A wake of the vertical blank task that comes with the frame it waits for
// does not cost that frame its servers.
void a_wake_at_the_frame_still_runs_the_vertical_blank_servers() {
    CoresRig m;
    Rig& r = m.r;
    const u32 first = g_exec.raw_alloc(22, MEMF_PUBLIC | MEMF_CLEAR);   // an Interrupt
    const u32 second = g_exec.raw_alloc(22, MEMF_PUBLIC | MEMF_CLEAR);  // another
    const u32 count = g_exec.raw_alloc(4, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(first != 0 && second != 0 && count != 0);
    // ADDQ.L #1,(A1) ; MOVEQ #0,D0 ; RTS
    r.code(kSub + 0x100, {0x5291, 0x7000, 0x4E75});
    g_jit.flush();
    r.put8(first + LN_TYPE, NT_INTERRUPT);
    r.put32(first + 14, count);         // is_Data
    r.put32(first + 18, kSub + 0x100);  // is_Code
    from_cpp(exec_lvo::AddIntServer, 5, first);
    m.cores.input = true;
    CHECK(g_exec.yield_in_native());  // the task waits for the next frame
    const u32 before = r.get32(count);
    // The frame starts, and a wake comes on its way: a second server.
    m.cores.now_us = g_video_timing.next_frame_us(m.cores.now_us);
    r.put8(second + LN_TYPE, NT_INTERRUPT);
    r.put32(second + 18, kSub + 0x200);
    r.code(kSub + 0x200, {0x7000, 0x4E75});  // MOVEQ #0,D0 ; RTS
    g_jit.flush();
    from_cpp(exec_lvo::AddIntServer, 5, second);
    CHECK(g_exec.yield_in_native());
    CHECK_EQ(r.get32(count), before + 1);
}

// The monitor's End of a task that forbids reaches it, as its processor lets
// no other take the lock, and ends its Forbid with it.
void an_end_of_a_forbidding_task_lets_the_others_in() {
    CoresRig m;
    Rig& r = m.r;
    // MOVEA.L 4.W,A6 ; ADDQ.B #1,TDNestCnt(A6) ; BRA.S itself
    r.code(kSub, {0x2C78, 0x0004, 0x522E, TDNestCnt, 0x60FE});
    g_jit.flush();
    const u32 task = start_code(r, "spins", kSub);
    const i32 id = slot_of(task);
    // The loop is the second block the task runs: ask as it goes in.
    m.cores.on_serialize = [&] {
        m.cores.on_serialize = [&] {
            CHECK(m.cores.lock.owned_by(0));
            g_exec.request_rescue(Rescue::End, static_cast<u32>(id), task);
        };
    };
    CHECK(g_exec.yield_in_native());
    CHECK_EQ(g_exec.scheduler().find(task), -1);
    CHECK(logged("exec: ending spins"));
    CHECK(nobody_owns(m));
}

// A processor drops the lock for its task's code only where another may come
// in: not in a patch run, and under Forbid only as the owner.
void chains_keep_the_lock_where_no_other_processor_may_come_in() {
    CoresRig m;
    Rig& r = m.r;
    const auto in_the_chain = [&](bool& held, bool& owned) {
        r.code(kSub, {0x4EF8, 0x0400});
        g_jit.flush();
        m.cores.on_serialize = [&] {
            held = m.cores.lock.held_by(0);
            owned = m.cores.lock.owned_by(0);
        };
        CHECK_EQ(r.go(kSub), ExitReason::Halt);
    };
    bool held = true;
    bool owned = true;
    in_the_chain(held, owned);
    CHECK(!held && !owned);
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    in_the_chain(held, owned);
    CHECK(!held && owned);
    CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);
    ExecTest::hold_switches(g_exec, 1);
    in_the_chain(held, owned);
    CHECK(held && !owned);
    ExecTest::hold_switches(g_exec, 0);
}

// Forbid, by the call or inline, pauses a processor running translated code
// before the forbidding task goes on, and keeps it out until Permit.
void forbid_pauses_the_processors_in_translated_code(bool inline_forbid) {
    CoresRig m;
    Rig& r = m.r;
    constexpr u32 kCounter = kData + 0x800;
    constexpr u32 kSeen = kData + 0x804;
    count_to(r, kSub, kCounter, 100);
    // ADDQ.B #1,TDNestCnt(A6) ; MOVE.L kCounter,kSeen ; JMP $400.w, and the
    // SUBQ.B of the inline PERMIT
    r.code(kSub + 0x100, {0x522E, TDNestCnt, 0x23F9, 0x0000, static_cast<u16>(kCounter), 0x0000,
                          static_cast<u16>(kSeen), 0x4EF8, 0x0400});
    r.code(kSub + 0x140, {0x532E, TDNestCnt, 0x4EF8, 0x0400});
    // JSR -Forbid(A6) ; JMP $400.w, and Permit
    r.code(kSub + 0x180, {0x4EAE, disp(exec_lvo::Forbid), 0x4EF8, 0x0400});
    r.code(kSub + 0x1C0, {0x4EAE, disp(exec_lvo::Permit), 0x4EF8, 0x0400});
    g_jit.flush();
    const u32 p_task = start_code(r, "counts", kSub);
    m.cores.input = true;
    m.cores.on_serialize = [&] { m.cores.run(1); };
    CHECK(g_exec.yield_in_native());  // it counts on processor 0
    CHECK(g_jit.in_translated_code(0));
    r.cpu().a[6] = r.base();
    CHECK_EQ(r.go(kSub + (inline_forbid ? 0x100 : 0x180)), ExitReason::Halt);
    CHECK(owner(m, 1));
    CHECK(!g_jit.in_translated_code(0));
    // What the monitor sees of the task running elsewhere is its own counts.
    TaskInfo info;
    CHECK(g_exec.task_info(static_cast<u32>(slot_of(p_task)), info));
    CHECK(!info.forbid);
    if (inline_forbid) {
        CHECK_EQ(r.get32(kSeen), 1u);
    }
    CHECK(m.cores.go(0));  // it comes for the lock, in vain
    CHECK_EQ(r.get32(kCounter), 1u);
    CHECK_EQ(r.go(kSub + (inline_forbid ? 0x140 : 0x1C0)), ExitReason::Halt);
    CHECK_EQ(m.cores.lock.owner(), LibraryLock<>::kNobody);
    CHECK(m.cores.go(0));  // it goes on to its end
    CHECK_EQ(r.get32(kCounter), 100u);
    CHECK_EQ(g_exec.scheduler().find(p_task), -1);
}

// A task that is kept off the first processor leaves it under Forbid or
// Disable too: it goes on on an idle one, which owns the lock from then on,
// and no other task runs on the way.
void a_forbidding_task_moves_to_an_idle_processor(i32 nest, i32 unnest) {
    CoresRig m;
    Rig& r = m.r;
    r.code(kSub, {0x4EAE, disp(nest), 0x4EF8, 0x0400});
    r.code(kSub + 0x40, {0x4E71, 0x6002, 0x4E71, 0x4EF8, 0x0400});  // NOP ; BRA.S ; JMP
    r.code(kSub + 0x80, {0x4EAE, disp(unnest), 0x4EF8, 0x0400});
    g_jit.flush();
    m.cores.input = true;
    u32 d_task = 0;
    bool high_ran = false;
    bool done = false;
    Body high_body = [&] { high_ran = true; };
    Body d_body = [&] {
        CHECK_EQ(t_core, 0u);
        r.cpu().a[6] = r.base();
        CHECK_EQ(r.go(kSub), ExitReason::Halt);
        CHECK(owner(m, 0));
        // Nowhere to go: no other processor halts for a task yet.
        g_exec.keep_off_first_core(d_task);
        g_jit.request_resched(0);
        CHECK_EQ(r.go(kSub + 0x40), ExitReason::Halt);
        CHECK_EQ(t_core, 0u);
        CHECK(owner(m, 0));
        g_exec.keep_off_first_core(0);
        g_jit.request_resched(0);
        CHECK_EQ(r.go(kSub + 0x40), ExitReason::Halt);
        r.cpu().a[6] = r.base();
        CHECK_EQ(r.go(kSub + 0x80), ExitReason::Halt);
        CHECK_EQ(t_core, 0u);
        CHECK(m.cores.go(1));  // it finds nothing to run
        CHECK(m.cores.halted[1]);
        r.cpu().a[6] = r.base();
        CHECK_EQ(r.go(kSub), ExitReason::Halt);
        CHECK_EQ(t_core, 0u);
        const u32 high = start_native(r, "high", high_body, 5);
        g_exec.keep_off_first_core(d_task);
        r.cpu().d[5] = 0x12345678;
        g_jit.request_resched(0);
        CHECK_EQ(r.go(kSub + 0x40), ExitReason::Halt);
        CHECK_EQ(t_core, 1u);
        CHECK_EQ(r.cpu().d[5], 0x12345678u);
        CHECK(owner(m, 1));
        CHECK_EQ(slot(slot_of(d_task)).core, 1);
        CHECK_EQ(m.cores.context_of(0), TaskHost::kCoreContext);
        CHECK_EQ(r.get8(d_task + TC_STATE), TS_RUN);
        CHECK(m.cores.go(0));  // it comes for the lock, in vain
        CHECK(!high_ran);
        CHECK(on_list(r, TaskReady, high));
        r.cpu().a[6] = r.base();
        CHECK_EQ(r.go(kSub + 0x80), ExitReason::Halt);
        CHECK(m.cores.go(0));
        CHECK(high_ran);
        done = true;
        g_exec.keep_off_first_core(0);
        g_exec.signal_task(slot(0).task_addr, 0x10000);
        CHECK_EQ(wait_signals(r, 0x20000), ExitReason::Halt);
    };
    d_task = start_native(r, "d", d_body);
    CHECK_EQ(wait_signals(r, 0x10000), ExitReason::Halt);
    CHECK(done);
}

// The processor it comes to may halt in a task that sleeps, and whose time
// is up: the moved task goes on first all the same, and still keeps the
// others out.
void a_forbidding_task_moves_before_a_sleeper_wakes(bool ended_before) {
    CoresRig m;
    Rig& r = m.r;
    r.code(kSub, {0x4EAE, disp(exec_lvo::Forbid), 0x4EF8, 0x0400});
    r.code(kSub + 0x40, {0x4E71, 0x6002, 0x4E71, 0x4EF8, 0x0400});  // NOP ; BRA.S ; JMP
    r.code(kSub + 0x80, {0x4EAE, disp(exec_lvo::Permit), 0x4EF8, 0x0400});
    g_jit.flush();
    m.cores.input = true;
    m.cores.now_us = 1;  // 0 is no clock
    u32 d_task = 0;
    bool woke = false;
    bool done = false;
    Body d_body = [&] {
        CHECK(m.cores.go(1));  // it takes the boot task, which sleeps there
        CHECK(m.cores.halted[1]);
        CHECK_EQ(m.cores.context_of(1), 0u);
        CHECK_EQ(slot(0).state, TaskState::Waiting);
        if (ended_before) {
            m.cores.now_us += 5000;
        }
        r.cpu().a[6] = r.base();
        CHECK_EQ(r.go(kSub), ExitReason::Halt);
        CHECK_EQ(t_core, 0u);
        CHECK(!woke);
        g_exec.keep_off_first_core(d_task);
        g_jit.request_resched(0);
        CHECK_EQ(r.go(kSub + 0x40), ExitReason::Halt);
        CHECK_EQ(t_core, 1u);
        CHECK(owner(m, 1));
        CHECK(!woke);
        m.cores.now_us += 5000;
        r.cpu().a[6] = r.base();
        CHECK_EQ(r.go(kSub + 0x80), ExitReason::Halt);
        CHECK(nobody_owns(m));
        done = true;
        g_exec.keep_off_first_core(0);
    };
    d_task = start_native(r, "d", d_body);
    CHECK(g_exec.yield_in_native());
    g_exec.sleep_us(1000);
    woke = true;
    CHECK(done);
}

// An idle processor wakes for a task it may take, not for one that only
// another may run, nor for a task no higher than those every processor runs.
void idle_processors_wake_for_the_tasks_they_may_take() {
    CoresRig m;
    Rig& r = m.r;
    u32 c_task = 0;
    Body d_body = [&] { CHECK_EQ(wait_signals(r, 0x10000), ExitReason::Halt); };
    Body c_body = [&] {
        // The boot task left for this processor to take.
        CHECK_EQ(m.cores.kicks_of(1), 1u);
        CHECK(m.cores.go(1));
    };
    CHECK(m.cores.go(1));  // takes nothing, and halts
    CHECK(m.cores.halted[1]);
    c_task = start_native(r, "c", c_body);
    // Its creator's processor has to run it first.
    CHECK_EQ(m.cores.kicks_of(1), 0u);
    CHECK(g_exec.yield_in_native());
    // The boot task, on processor 1.
    CHECK_EQ(m.cores.context_of(1), 0u);
    CHECK_EQ(m.cores.context_of(0), static_cast<u32>(slot_of(c_task)));
    const u32 d_task = start_native(r, "d", d_body);
    CHECK(g_exec.yield_in_native());  // d runs here and waits; back to boot
    CHECK_EQ(slot(slot_of(d_task)).state, TaskState::Waiting);
    CHECK_EQ(slot(slot_of(d_task)).stack_core, -1);
    m.cores.kicks.clear();
    // Every processor runs a task of its priority.
    g_exec.signal_task(d_task, 0x10000);
    CHECK(m.cores.kicks.empty());
    // Lower than what they run.
    r.cpu().a[1] = d_task;
    r.cpu().d[0] = static_cast<u32>(-1);
    CHECK_EQ(r.exec(exec_lvo::SetTaskPri), ExitReason::Halt);
    CHECK(m.cores.kicks.empty());
    // Higher: the other processor has to give way at once. This one gives way
    // at its next block, to d, which runs to its end.
    from_cpp(exec_lvo::SetTaskPri, 5, d_task);
    CHECK_EQ(m.cores.kicks_of(0), 1u);
    CHECK_EQ(m.cores.kicks_of(1), 0u);
    r.code(kSub, {0x4EF8, 0x0400});
    g_jit.flush();
    CHECK_EQ(r.go(kSub), ExitReason::Halt);
    CHECK_EQ(g_exec.scheduler().find(d_task), -1);
}

// A task whose stack an idle processor halts on is that processor's alone to
// take, and waking it kicks that processor.
void a_task_an_idle_processor_stands_on_wakes_there() {
    CoresRig m;
    Rig& r = m.r;
    bool woke = false;
    Body w_body = [&] {
        CHECK(m.cores.go(1));  // processor 1 takes the boot task
        CHECK_EQ(wait_signals(r, 0x10000), ExitReason::Halt);
        CHECK_EQ(r.cpu().d[0], 0x10000u);
        woke = true;
        CHECK(m.cores.go(1));
    };
    m.cores.input = true;
    const u32 w_task = start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());
    CHECK(m.cores.go(0));  // w waits there with nothing else to run
    CHECK(m.cores.halted[0]);
    const i32 w_slot = slot_of(w_task);
    CHECK_EQ(slot(w_slot).stack_core, 0);
    m.cores.kicks.clear();
    g_exec.signal_task(w_task, 0x10000);
    CHECK_EQ(m.cores.kicks_of(0), 1u);
    CHECK_EQ(slot(w_slot).state, TaskState::Ready);
    CHECK(!g_exec.yield_in_native());  // not this processor's to take
    CHECK(!g_exec.let_run(w_task));
    CHECK(m.cores.go(0));
    CHECK(woke);
}

// A wake between the processor's last look and its halt ends the halt.
void a_kick_before_the_halt_ends_it() {
    CoresRig m;
    Rig& r = m.r;
    m.cores.before_halt = [&] {
        t_core = 1;
        (void)ExecTest::acquire(g_exec);  // a processor without a task
        g_exec.signal_task(m.boot, SIGBREAKF_CTRL_C);
        ExecTest::release(g_exec);
        t_core = 0;
    };
    m.cores.input = true;
    CHECK_EQ(wait_signals(r, SIGBREAKF_CTRL_C), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], SIGBREAKF_CTRL_C);
    CHECK_EQ(m.cores.halts[0], 1u);
    CHECK_EQ(m.cores.context_of(1), kNoContext);  // the thread stayed here
}

// A task of another processor's, running or ready there, is not taken by one
// that runs below it, and let_run keeps to that.
void let_run_takes_no_task_below_one_running_elsewhere() {
    CoresRig m;
    Rig& r = m.r;
    bool looked = false;
    Body h_body = [&] {
        CHECK(m.cores.go(0));
        wait_signals(r, 0x10000);
    };
    Body none = [] {};
    Body w_body = [&] {
        CHECK(m.cores.go(1));  // processor 1 takes the boot task
        const u32 low = new_task(r, "low", -1);
        CHECK_EQ(g_exec.spawn_native(low, run_body, &none, -1, false), low);
        CHECK(!g_exec.let_run(low));  // h runs above it on processor 1
        CHECK_EQ(slot(slot_of(low)).state, TaskState::Ready);
        looked = true;
        CHECK(m.cores.go(1));
    };
    start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());
    start_native(r, "h", h_body, 5);
    CHECK(g_exec.yield_in_native());  // h takes processor 1
    CHECK(looked);
}

// A task the idle poll wakes is taken up at once, without a halt.
void a_wake_from_the_idle_poll_needs_no_halt() {
    CoresRig m;
    Rig& r = m.r;
    m.cores.input = true;
    m.cores.on_poll = [&] { g_exec.signal_task(m.boot, SIGBREAKF_CTRL_C); };
    CHECK_EQ(wait_signals(r, SIGBREAKF_CTRL_C), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], SIGBREAKF_CTRL_C);
    CHECK_EQ(m.cores.halts[0], 0u);
}

// A task running on another processor counts: the boot task waiting for it is
// not taken to wait for good.
void a_task_running_elsewhere_keeps_every_task_from_waiting() {
    CoresRig m;
    Rig& r = m.r;
    Body w_body = [&] {
        // Processor 1 takes the boot task, which waits and looks round once
        // after an interrupt.
        m.cores.interrupted = true;
        CHECK(m.cores.go(1));
        CHECK(m.cores.halted[1]);
        CHECK_EQ(m.cores.halts[1], 2u);
        CHECK(!logged_containing("every task waits"));
        CHECK_EQ(slot(0).state, TaskState::Waiting);
        g_exec.signal_task(m.boot, 0x10000);
        CHECK(m.cores.go(1));
    };
    start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());
    CHECK_EQ(wait_signals(r, 0x10000), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x10000u);
    CHECK(!logged_containing("every task waits"));
}

// A task woken for a halted processor to take counts as well.
void a_ready_task_of_another_processor_keeps_every_task_from_waiting() {
    CoresRig m;
    Rig& r = m.r;
    Body w_body = [&] {
        CHECK(m.cores.go(1));
        CHECK_EQ(wait_signals(r, 0x10000), ExitReason::Halt);
        g_exec.signal_task(m.boot, 0x20000);
        CHECK(m.cores.go(1));
    };
    const u32 w_task = start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());
    CHECK(m.cores.go(0));
    CHECK(m.cores.halted[0]);
    g_exec.signal_task(w_task, 0x10000);
    // Nothing runs and nothing here is ready, but w is, on processor 0.
    m.cores.interrupted = true;
    CHECK_EQ(wait_signals(r, 0x20000), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x20000u);
    CHECK_EQ(m.cores.halts[1], 2u);
    CHECK(!logged_containing("every task waits"));
}

// When every task waits, the processor that finds it wakes the boot task
// where it halts, and that processor gives the boot task's wait up.
void every_task_waiting_ends_the_boot_tasks_wait_where_it_halts() {
    CoresRig m;
    Rig& r = m.r;
    Body w_body = [&] {
        CHECK(m.cores.go(1));  // processor 1 takes the boot task, which waits
        CHECK(m.cores.halted[1]);
        m.cores.kicks.clear();
        m.cores.interrupted = true;  // this processor looks round first
        wait_signals(r, 0x20000);    // no one runs, and no one can wake
        check::fail(__FILE__, __LINE__, "the wait ended");
    };
    start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());
    CHECK_EQ(wait_signals(r, 0x10000), ExitReason::Unimplemented);
    CHECK(logged("exec: every task waits"));
    CHECK(m.cores.kicks_of(1) >= 1);
    CHECK_EQ(m.cores.context_of(1), 0u);
    r.cpu().exit = ExitReason::None;
}

// A higher task preempts every processor that runs a lower one. One with
// nothing it may take parks its task and halts on its stack, and takes it up
// again once the higher task waits.
void a_processor_with_nothing_to_take_parks_its_task() {
    CoresRig m;
    Rig& r = m.r;
    u32 h_task = 0;
    u32 w_task = 0;
    bool went_on = false;
    Body h_body = [&] {
        CHECK_EQ(wait_signals(r, 0x10000), ExitReason::Halt);
        // Woken: it runs, so processor 0 has to give way.
        CHECK(m.cores.go(0));
        CHECK(m.cores.halted[0]);
        const i32 w = slot_of(w_task);
        CHECK_EQ(slot(w).state, TaskState::Ready);
        CHECK_EQ(slot(w).stack_core, 0);
        CHECK(on_list(r, TaskReady, w_task));
        CHECK_EQ(r.get8(w_task + TC_STATE), TS_READY);
        m.cores.kicks.clear();
        CHECK_EQ(wait_signals(r, 0x20000), ExitReason::Halt);
    };
    Body w_body = [&] {
        CHECK(m.cores.go(1));  // processor 1 takes the boot task
        // A guest block looks at what became due.
        r.code(kSub, {0x4EF8, 0x0400});
        g_jit.flush();
        CHECK_EQ(r.go(kSub), ExitReason::Halt);
        went_on = true;
        CHECK_EQ(r.get8(w_task + TC_STATE), TS_RUN);
        CHECK(m.cores.go(1));
    };
    m.cores.input = true;
    h_task = start_native(r, "h", h_body, 5);
    CHECK(g_exec.yield_in_native());  // h runs here and waits
    w_task = start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());  // w runs here; the boot task moves on
    // On processor 1.
    m.cores.kicks.clear();
    g_exec.signal_task(h_task, 0x10000);
    CHECK_EQ(m.cores.kicks_of(0), 1u);
    CHECK(g_exec.yield_in_native());  // h takes this processor
    // h waited again: processor 0 was kicked for the parked w.
    CHECK(m.cores.kicks_of(0) >= 1);
    CHECK(m.cores.go(0));
    CHECK(went_on);
}

// A new task starts on its creator's processor, and any may take it after.
void a_new_task_starts_on_its_creators_processor() {
    CoresRig m;
    Rig& r = m.r;
    u32 n_task = 0;
    Body w_body = [&] {
        CHECK(m.cores.go(1));  // processor 1 takes the boot task
        // n is processor 1's to start; this one has nothing to take.
        CHECK(!g_exec.yield_in_native());
        CHECK(m.cores.go(1));
        CHECK(g_exec.yield_in_native());  // now n may be taken here
        check::fail(__FILE__, __LINE__, "n gave this processor back");
    };
    Body n_body = [&] {
        CHECK(g_exec.yield_in_native());  // ready again, taken by anyone
        CHECK_EQ(m.cores.context_of(0), static_cast<u32>(slot_of(n_task)));
        CHECK(m.cores.go(1));
    };
    start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());
    n_task = start_native(r, "n", n_body);
    CHECK_EQ(slot(slot_of(n_task)).start_core, 1);
    CHECK(m.cores.go(0));
    CHECK(g_exec.yield_in_native());  // processor 1 starts n
    CHECK_EQ(slot(slot_of(n_task)).start_core, -1);
    CHECK(m.cores.go(0));
    CHECK_EQ(m.cores.context_of(0), static_cast<u32>(slot_of(n_task)));
}

// An End from the monitor of the code a shell, or the boot task, runs on
// another processor stops it there: it runs nothing more.
void an_end_stops_code_running_on_another_processor(bool of_boot) {
    CoresRig m;
    Rig& r = m.r;
    ExitReason ran = ExitReason::None;
    u32 calls = 0;
    const u16 probe = g_jit.add_native(
        [](void* ctx, Machine&) { ++*static_cast<u32*>(ctx); }, &calls, "probe");
    // A native, run again and again until the monitor ends the code.
    r.code(kSub, {static_cast<u16>(0xA000 | probe), 0x60FC});
    g_jit.flush();
    // Runs the loop on this processor, handing the thread to processor other as
    // it starts.
    const auto loop_here = [&](u32 other) {
        m.cores.on_serialize = [&m, other] { m.cores.run(other); };
        ran = g_jit.call_guest(kSub, 1000);
        r.cpu().exit = ExitReason::None;
    };
    u32 s_task = 0;
    const auto end_it = [&] {
        const u32 task = of_boot ? m.boot : s_task;
        const i32 id = of_boot ? 0 : slot_of(s_task);
        g_exec.request_rescue(Rescue::End, static_cast<u32>(id), task);
        g_exec.run_rescue();
        CHECK(!ExecTest::rescue_pending(g_exec));
        CHECK(ExecTest::task_stop(g_exec, id));
        CHECK(!g_jit.in_translated_code(of_boot ? 1 : 0));
    };
    Body s_body = [&] {
        CHECK(m.cores.go(1));  // processor 1 takes the boot task
        if (of_boot) {
            end_it();
        } else {
            loop_here(1);
        }
        CHECK(m.cores.go(1));
    };
    s_task = start_native(r, "shell", s_body);
    CHECK(g_exec.yield_in_native());
    if (of_boot) {
        loop_here(0);  // the boot task runs its loop on processor 1
    } else {
        CHECK(m.cores.go(0));  // the shell runs its loop on processor 0
        end_it();
        CHECK(m.cores.go(0));
    }
    CHECK_EQ(ran, ExitReason::Stopped);
    CHECK_EQ(calls, 0u);  // not even the native the block ended at
    CHECK(logged_containing("exec: ending "));
}

// An End of a shell waiting in its code on another processor, which stands on
// its stack, is routed there and ends the wait.
void an_end_of_a_waiting_task_is_carried_out_where_it_halts() {
    CoresRig m;
    Rig& r = m.r;
    ExitReason ran = ExitReason::None;
    Body s_body = [&] {
        CHECK(m.cores.go(1));  // processor 1 takes the boot task
        ran = wait_signals(r, 0x10000);
        r.cpu().exit = ExitReason::None;
        CHECK(m.cores.go(1));
    };
    m.cores.input = true;
    const u32 s_task = start_native(r, "shell", s_body);
    CHECK(g_exec.yield_in_native());
    CHECK(m.cores.go(0));  // s waits on processor 0
    CHECK(m.cores.halted[0]);
    const i32 s = slot_of(s_task);
    m.cores.kicks.clear();
    g_exec.request_rescue(Rescue::End, static_cast<u32>(s), s_task);
    g_exec.run_rescue();
    CHECK(ExecTest::rescue_pending(g_exec));
    CHECK_EQ(m.cores.kicks_of(0), 1u);
    CHECK(m.cores.go(0));
    CHECK(!ExecTest::rescue_pending(g_exec));
    CHECK_EQ(ran, ExitReason::Stopped);
    CHECK(logged("exec: ending shell"));
}

// An End of a program task running on another processor removes it there and
// then, once that processor is paused.
void an_end_of_a_program_task_on_another_processor_removes_it() {
    CoresRig m;
    Rig& r = m.r;
    constexpr u32 kCounter = kData + 0x800;
    count_to(r, kSub, kCounter, 1000000);
    const u32 p_task = start_code(r, "p", kSub);
    const i32 p = slot_of(p_task);
    m.cores.input = true;
    m.cores.on_serialize = [&] { m.cores.run(1); };
    CHECK(g_exec.yield_in_native());
    g_exec.request_rescue(Rescue::End, static_cast<u32>(p), p_task);
    g_exec.run_rescue();
    CHECK(!ExecTest::rescue_pending(g_exec));
    CHECK(logged("exec: removing p"));
    CHECK_EQ(slot(p).state, TaskState::Removed);
    CHECK_EQ(r.get32(kCounter), 1u);
    CHECK(m.cores.go(0));
    CHECK_EQ(r.get32(kCounter), 1u);
}

enum class BlockedIn { Wait, Semaphore, Sleep };

// A task removed while its processor halts on its stack never leaves the wait
// it was in: the processor goes on on a stack of its own, and the task's goes.
void a_waiting_task_removed_from_another_processor_never_returns(BlockedIn in,
                                                                 bool stop_first) {
    CoresRig m;
    Rig& r = m.r;
    constexpr u32 kSem = kData + 0x600;
    u32 ends = 0;
    g_exec.set_task_end_hook(
        [](void* ctx, u32, bool) { ++*static_cast<u32*>(ctx); }, &ends);
    r.cpu().a[0] = kSem;
    CHECK_EQ(r.exec(exec_lvo::InitSemaphore), ExitReason::Halt);
    r.cpu().a[0] = kSem;
    CHECK_EQ(r.exec(exec_lvo::ObtainSemaphore), ExitReason::Halt);
    // A native of a run, as dos Delay, that sleeps.
    const u16 sleeper = g_jit.add_native(
        [](void*, Machine&) { g_exec.sleep_us(1000); }, nullptr, "sleeper");
    r.code(kSub, {static_cast<u16>(0xA000 | sleeper), 0x4EF8, 0x0400});
    g_jit.flush();
    Body w_body = [&] {
        CHECK(m.cores.go(1));  // processor 1 takes the boot task
        if (in == BlockedIn::Wait) {
            wait_signals(r, 0x10000);
        } else if (in == BlockedIn::Semaphore) {
            r.cpu().a[0] = kSem;
            r.exec(exec_lvo::ObtainSemaphore);
        } else {
            r.go(kSub);
        }
        check::fail(__FILE__, __LINE__, "a removed task went on");
    };
    Body t_body = [&] { CHECK(m.cores.go(0)); };
    m.cores.input = true;
    const u32 w_task = start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());
    CHECK(m.cores.go(0));  // w waits on processor 0
    const i32 w = slot_of(w_task);
    if (stop_first) {
        g_exec.stop_code_of(w_task);  // its run is to end as well
    }
    m.cores.kicks.clear();
    from_cpp(exec_lvo::RemTask, 0, w_task);
    CHECK(m.cores.kicks_of(0) >= 1);
    CHECK(m.cores.go(0));
    CHECK(m.cores.halted[0]);
    CHECK_EQ(m.cores.context_of(0), TaskHost::kCoreContext);
    CHECK(m.cores.was_destroyed(static_cast<u32>(w)));
    CHECK_EQ(ends, 1u);
    start_native(r, "t", t_body);
    CHECK(g_exec.yield_in_native());  // t runs here, the boot task moves
    CHECK_EQ(m.cores.context_of(0), 0u);
    CHECK_EQ(ends, 1u);
}

// A processor whose task ends, with nothing else to take, leaves it for a
// stack of its own: the task's stack, memory, program and slot are free at
// once. It takes later tasks from there, and the processor that called
// enter_core does the same on that stack.
void a_removed_tasks_stack_and_memory_go_at_once() {
    CoresRig m;
    Rig& r = m.r;
    const u16 id = g_jit.add_native(
        [](void* ctx, Machine&) { CHECK(static_cast<CoresRig*>(ctx)->cores.go(1)); }, &m, "go1");
    r.code(kSub, {static_cast<u16>(0xA000 | id), 0x4E75});
    g_jit.flush();
    m.cores.input = true;
    const u32 kid = new_task(r, "kid", 0);
    const u32 before = g_exec.free_bytes();
    own_memory(r, kid);
    CHECK_EQ(g_exec.spawn(kid, kSub, 0, false), kid);
    const u32 program = program_of(kid);
    const i32 k = slot_of(kid);
    CHECK(g_exec.yield_in_native());  // kid runs here; the boot task moves on
    CHECK(m.cores.go(0));             // kid returns, which ends it
    CHECK(m.cores.halted[0]);
    CHECK_EQ(m.cores.context_of(0), TaskHost::kCoreContext);
    CHECK_EQ(slot(k).state, TaskState::Free);
    CHECK(m.cores.was_destroyed(static_cast<u32>(k)));
    CHECK(!ExecTest::program_alive(g_exec, program));
    CHECK_EQ(g_exec.free_bytes(), before);

    // q runs here, and processor 0 takes the boot task.
    Body q_body = [&] { CHECK(m.cores.go(0)); };
    const u32 q = start_native(r, "q", q_body);
    const i32 q_slot = slot_of(q);
    CHECK(g_exec.yield_in_native());
    CHECK_EQ(m.cores.context_of(0), 0u);
    CHECK_EQ(find_task(r), m.boot);
    CHECK_EQ(read_exec_base(r, ThisTask, false), m.boot);
    CHECK(m.cores.go(1));  // q ends there
    CHECK(m.cores.halted[1]);
    CHECK_EQ(m.cores.context_of(1), TaskHost::kCoreContext + 1);
    CHECK(m.cores.was_destroyed(static_cast<u32>(q_slot)));
    CHECK_EQ(find_task(r), m.boot);
}

// On its own stack a processor polls with no task current: code a poll runs
// sees none, and no task is switched to in the middle of it.
void a_processor_polls_on_a_stack_of_its_own() {
    CoresRig m;
    Rig& r = m.r;
    constexpr u32 kCounter = kData + 0x800;
    constexpr u32 kSeen = kData + 0x804;
    // MOVEA.L 4.W,A6 ; MOVE.L ThisTask(A6),kSeen ; ADDQ.L #1,kCounter ; RTS
    r.code(kSub, {0x2C78, 0x0004, 0x23EE, ThisTask, 0x0000, static_cast<u16>(kSeen), 0x52B9,
                  0x0000, static_cast<u16>(kCounter), 0x4E75});
    r.put32(kCounter, 0);
    r.put32(kSeen, ~0u);
    g_jit.flush();
    bool polled = false;
    bool ran = false;
    Body q_body = [&] {
        CHECK_EQ(wait_signals(r, 0x10000), ExitReason::Halt);
        CHECK(polled);
        ran = true;
        CHECK(m.cores.go(1));
    };
    Body w_body = [&] {
        CHECK(m.cores.go(1));  // processor 1 takes the boot task
        from_cpp(exec_lvo::Forbid);
        from_cpp(exec_lvo::RemTask);  // itself, outside any run
        check::fail(__FILE__, __LINE__, "a removed task went on");
    };
    m.cores.input = true;
    const u32 q = start_native(r, "q", q_body);
    CHECK(g_exec.yield_in_native());  // q runs here and waits
    start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());
    CHECK(m.cores.go(0));  // w removes itself there
    CHECK(m.cores.halted[0]);
    CHECK(nobody_owns(m));
    CHECK_EQ(m.cores.context_of(0), TaskHost::kCoreContext);
    m.cores.on_poll = [&] {
        g_exec.signal_task(q, 0x10000);
        m.cores.slice_ended[0] = true;
        CHECK_EQ(g_jit.call_guest(kSub, 100), ExitReason::Returned);
        CHECK_EQ(g_exec.this_task(), 0u);
        polled = true;
    };
    CHECK(m.cores.go(0));  // processor 0 polls, then takes q
    CHECK(ran);
    CHECK_EQ(r.get32(kCounter), 1u);
    CHECK_EQ(r.get32(kSeen), 0u);
}

// Every task waiting is found from a processor's own stack too, which wakes
// the boot task where it halts.
void every_task_waiting_is_found_from_a_processors_own_stack() {
    CoresRig m;
    Rig& r = m.r;
    Body w_body = [&] {
        CHECK(m.cores.go(1));  // processor 1 takes the boot task, which waits
        CHECK(m.cores.halted[1]);
        m.cores.kicks.clear();
        m.cores.interrupted = true;  // the next halt here looks round once
    };
    start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());
    CHECK_EQ(wait_signals(r, 0x10000), ExitReason::Unimplemented);
    CHECK(logged("exec: every task waits"));
    CHECK(m.cores.kicks_of(1) >= 1);
    CHECK_EQ(m.cores.context_of(0), TaskHost::kCoreContext);
    r.cpu().exit = ExitReason::None;
}

// A task another processor runs is on no list, yet FindTask finds it by its
// name. While a processor keeps the others out, under Forbid, Disable or the
// inline FORBID, the tasks they run are on TaskReady, as preempted ones are,
// and one removed meanwhile, alone or with its parent's others, stays off.
void tasks_running_elsewhere_are_found_and_listed_under_forbid(bool with_the_children) {
    CoresRig m;
    Rig& r = m.r;
    r.put32(m.boot + LN_NAME, r.str(kData + 0x500, "boot"));
    u32 w_task = 0;
    Body w_body = [&] {
        CHECK(m.cores.go(1));  // processor 1 takes the boot task
        // The boot task waits under Forbid, which lets this processor on.
        CHECK_EQ(times_listed(r, TaskReady, w_task), 0u);
        CHECK_EQ(r.get8(w_task + TC_STATE), TS_RUN);
        g_exec.signal_task(m.boot, 0x10000);
        CHECK(m.cores.go(1));
        // The boot task runs there, and is kept out from here in turn.
        CHECK_EQ(find_named(r, "boot"), m.boot);
        from_cpp(exec_lvo::Forbid);
        CHECK_EQ(times_listed(r, TaskReady, m.boot), 1u);
        // Naming the boot task anew lists the one it names.
        const u32 renamed = new_task(r, "renamed", 0);
        g_exec.set_this_task(renamed);
        CHECK_EQ(times_listed(r, TaskReady, m.boot), 0u);
        CHECK_EQ(times_listed(r, TaskReady, renamed), 1u);
        g_exec.set_this_task(m.boot);
        CHECK_EQ(times_listed(r, TaskReady, renamed), 0u);
        CHECK_EQ(times_listed(r, TaskReady, m.boot), 1u);
        from_cpp(exec_lvo::Permit);
        CHECK_EQ(times_listed(r, TaskReady, m.boot), 0u);
        CHECK_EQ(r.get8(m.boot + TC_STATE), TS_RUN);
        (void)m.cores.go(1);  // removed meanwhile
    };
    m.cores.input = true;
    w_task = start_native(r, "w", w_body);
    const i32 w = slot_of(w_task);
    CHECK(g_exec.yield_in_native());
    // The boot task, on processor 1; w runs on processor 0.
    CHECK_EQ(find_named(r, "w"), w_task);
    // Blocking gives a Forbid up, and waking takes it back.
    from_cpp(exec_lvo::Forbid);
    CHECK_EQ(times_listed(r, TaskReady, w_task), 1u);
    CHECK_EQ(wait_signals(r, 0x10000), ExitReason::Halt);
    CHECK_EQ(times_listed(r, TaskReady, w_task), 1u);
    from_cpp(exec_lvo::Permit);

    Body none = [] {};
    const u32 other = start_native(r, "other", none);
    const auto expect = [&](bool listed) {
        CHECK_EQ(times_listed(r, TaskReady, w_task), listed ? 1u : 0u);
        CHECK_EQ(times_listed(r, TaskWait, w_task), 0u);
        CHECK_EQ(r.get8(w_task + TC_STATE), listed ? TS_READY : TS_RUN);
        CHECK_EQ(times_listed(r, TaskReady, other), 1u);
        CHECK_EQ(find_named(r, "w"), w_task);
    };
    expect(false);
    CHECK_EQ(slot(w).state, TaskState::Running);
    CHECK_EQ(slot(w).core, 0);
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    expect(true);
    CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);
    expect(false);
    CHECK_EQ(r.exec(exec_lvo::Disable), ExitReason::Halt);
    expect(true);
    CHECK_EQ(r.exec(exec_lvo::Enable), ExitReason::Halt);
    expect(false);

    // A program's own FORBID, before it walks the list.
    struct Probe {
        Rig* r;
        u32 task;
        std::vector<u32> seen;
    } probe{&r, w_task, {}};
    const u16 id = g_jit.add_native(
        [](void* ctx, Machine&) {
            Probe& p = *static_cast<Probe*>(ctx);
            p.seen.push_back(times_listed(*p.r, TaskReady, p.task));
        },
        &probe, "walk");
    const u16 call = static_cast<u16>(0xA000 | id);
    // ADDQ.B #1,TDNestCnt(A6) and SUBQ.B, then JMP $400.w
    r.code(kSub, {0x522E, TDNestCnt, call, 0x532E, TDNestCnt, call, 0x4EF8, 0x0400});
    g_jit.flush();
    r.cpu().a[6] = r.base();
    CHECK_EQ(r.go(kSub), ExitReason::Halt);
    CHECK((probe.seen == std::vector<u32>{1, 0}));

    // Listed, a task follows its priority, and stays on a list built again.
    from_cpp(exec_lvo::Forbid);
    from_cpp(exec_lvo::SetTaskPri, 3, w_task);
    CHECK_EQ(r.walk(r.base() + TaskReady).front(), w_task);
    CHECK_EQ(times_listed(r, TaskReady, w_task), 1u);
    from_cpp(exec_lvo::SetTaskPri, static_cast<u32>(-3), w_task);
    CHECK_EQ(r.walk(r.base() + TaskReady).back(), w_task);
    CHECK_EQ(times_listed(r, TaskReady, w_task), 1u);
    from_cpp(exec_lvo::SetTaskPri, 0, w_task);
    r.put32(other + LN_SUCC, 1);  // written over by a program
    from_cpp(exec_lvo::SetTaskPri, 0, other);
    CHECK(logged_containing("is off its list"));
    expect(true);
    from_cpp(exec_lvo::Permit);
    expect(false);

    CHECK(m.cores.go(0));  // w keeps the boot task out for a while
    from_cpp(exec_lvo::Forbid);
    expect(true);
    if (with_the_children) {
        g_exec.end_child_tasks();
    } else {
        from_cpp(exec_lvo::RemTask, 0, w_task);
    }
    const u32 others = with_the_children ? 0 : 1;
    CHECK_EQ(times_listed(r, TaskReady, w_task), 0u);
    CHECK_EQ(times_listed(r, TaskReady, other), others);
    CHECK_EQ(find_named(r, "w"), 0u);
    from_cpp(exec_lvo::Permit);
    CHECK_EQ(times_listed(r, TaskReady, w_task), 0u);
    CHECK_EQ(times_listed(r, TaskReady, other), others);
    CHECK(m.cores.go(0));  // processor 0 leaves it
    CHECK(m.cores.was_destroyed(static_cast<u32>(w)));
}

// A native task removed while another processor runs it takes no semaphore
// either: it is left for good where it asks.
void a_removed_native_task_takes_no_semaphore() {
    CoresRig m;
    Rig& r = m.r;
    constexpr u32 kSem = kData + 0x600;
    r.cpu().a[0] = kSem;
    CHECK_EQ(r.exec(exec_lvo::InitSemaphore), ExitReason::Halt);
    bool asked = false;
    Body w_body = [&] {
        CHECK(!m.cores.go(1));  // removed meanwhile
        asked = true;
        LibraryCall args;
        args.a[0] = kSem;
        u32 d0 = 0;
        g_exec.call_library(g_exec.exec_base(), exec_lvo::ObtainSemaphore, args, d0);
        check::fail(__FILE__, __LINE__, "a removed task went on");
    };
    m.cores.input = true;
    const u32 w_task = start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());
    from_cpp(exec_lvo::RemTask, 0, w_task);
    CHECK(m.cores.go(0));
    CHECK(asked);
    CHECK_EQ(r.get32(kSem + SS_OWNER), 0u);
    CHECK_EQ(r.get16(kSem + SS_NESTCOUNT), 0u);
}

// A suspended task removed from another processor runs no further, also when
// nothing else is left that could wake it.
void a_suspended_task_removed_from_another_processor_runs_no_further() {
    CoresRig m;
    Rig& r = m.r;
    constexpr u32 kCounter = kData + 0x800;
    count_to(r, kSub, kCounter, 1000000);
    const u32 p_task = start_code(r, "p", kSub);
    const i32 p = slot_of(p_task);
    m.cores.on_serialize = [&] { m.cores.run(1); };
    CHECK(g_exec.yield_in_native());
    g_exec.request_rescue(Rescue::Suspend, static_cast<u32>(p), p_task);
    g_exec.run_rescue();
    m.cores.input = true;
    CHECK(m.cores.go(0));  // p halts, suspended, on processor 0
    from_cpp(exec_lvo::RemTask, 0, p_task);
    m.cores.input = false;
    // Every task waits: the boot task's wait is given up, and p stays gone.
    CHECK_EQ(wait_signals(r, SIGBREAKF_CTRL_C), ExitReason::Unimplemented);
    CHECK_EQ(r.get32(kCounter), 1u);
    r.cpu().exit = ExitReason::None;
}

// A native task removed while another processor runs it starts no run, and
// ends as it returns.
void a_removed_native_task_starts_no_run() {
    CoresRig m;
    Rig& r = m.r;
    constexpr u32 kCounter = kData + 0x800;
    u32 ends = 0;
    g_exec.set_task_end_hook(
        [](void* ctx, u32, bool) { ++*static_cast<u32*>(ctx); }, &ends);
    bool returned = false;
    Body w_body = [&] {
        CHECK(!m.cores.go(1));  // removed meanwhile
        CHECK_EQ(g_jit.call_guest(kSub, 1000), ExitReason::Stopped);
        CHECK_EQ(r.get32(kCounter), 0u);
        returned = true;
    };
    // ADDQ.L #1,kCounter ; RTS
    r.code(kSub, {0x52B9, 0x0000, static_cast<u16>(kCounter), 0x4E75});
    r.put32(kCounter, 0);
    g_jit.flush();
    const u32 w_task = start_native(r, "w", w_body);
    const u32 w_addr = w_task;
    CHECK(g_exec.yield_in_native());
    r.cpu().a[1] = w_addr;
    CHECK_EQ(r.exec(exec_lvo::RemTask), ExitReason::Halt);
    // Its memory may be someone else's now.
    r.put8(w_task + TC_TDNESTCNT, 0x42);
    CHECK(m.cores.go(0));
    CHECK(returned);
    CHECK_EQ(r.get8(w_task + TC_TDNESTCNT), 0x42u);
    CHECK_EQ(ends, 1u);
}

// stop_code_of ends the code a task runs on another processor, which runs no
// further block of it.
void stop_code_of_ends_code_on_another_processor() {
    CoresRig m;
    Rig& r = m.r;
    u32 s_task = 0;
    ExitReason ran = ExitReason::None;
    constexpr u32 kCounter = kData + 0x800;
    Body s_body = [&] {
        CHECK(m.cores.go(1));
        // ADDQ.L #1,kCounter ; BRA.S the start
        r.code(kSub, {0x52B9, 0x0000, static_cast<u16>(kCounter), 0x60F8});
        r.put32(kCounter, 0);
        g_jit.flush();
        m.cores.on_serialize = [&] { m.cores.run(1); };
        ran = g_jit.call_guest(kSub, 1000);
        r.cpu().exit = ExitReason::None;
        CHECK(m.cores.go(1));
    };
    s_task = start_native(r, "s", s_body);
    CHECK(g_exec.yield_in_native());
    CHECK(m.cores.go(0));
    g_exec.stop_code_of(s_task);
    CHECK_EQ(r.get32(kCounter), 1u);
    CHECK(m.cores.go(0));
    CHECK_EQ(ran, ExitReason::Stopped);
    CHECK_EQ(r.get32(kCounter), 1u);
}

// RemTask of a task running on another processor pauses it first; it runs
// nothing more, and its stack, memory and program stay until that processor
// leaves it, which it does at once.
void rem_task_of_a_task_on_another_processor_waits_for_it_to_leave() {
    CoresRig m;
    Rig& r = m.r;
    constexpr u32 kCounter = kData + 0x800;
    count_to(r, kSub, kCounter, 1000000);
    // JSR -RemTask(A6) ; JMP $400.w, translated before p runs.
    r.code(kSub + 0x100, {0x4EAE, disp(exec_lvo::RemTask), 0x4EF8, 0x0400});
    g_jit.flush();
    const u32 p_task = new_task(r, "p", 0);
    Body t_body = [&] { CHECK(m.cores.go(0)); };
    const u32 t_task = new_task(r, "t", 0);
    const u32 before = g_exec.free_bytes();
    own_memory(r, p_task);
    CHECK_EQ(g_exec.spawn(p_task, kSub, 0, false), p_task);
    const u32 program = program_of(p_task);
    const i32 p = slot_of(p_task);
    m.cores.on_serialize = [&] { m.cores.run(1); };
    CHECK(g_exec.yield_in_native());  // p runs on processor 0, we on 1
    CHECK_EQ(m.cores.context_of(0), static_cast<u32>(p));
    r.cpu().a[1] = p_task;
    r.cpu().a[6] = r.base();
    CHECK_EQ(r.go(kSub + 0x100), ExitReason::Halt);
    CHECK_EQ(slot(p).state, TaskState::Removed);
    CHECK_EQ(r.get32(kCounter), 1u);
    CHECK(!m.cores.was_destroyed(static_cast<u32>(p)));
    CHECK(ExecTest::program_alive(g_exec, program));
    CHECK(g_exec.free_bytes() < before);
    ExecTest::reap(g_exec);
    CHECK(!m.cores.was_destroyed(static_cast<u32>(p)));
    CHECK(ExecTest::program_alive(g_exec, program));
    CHECK(m.cores.go(0));  // processor 0 finds it gone and leaves it
    CHECK(m.cores.halted[0]);
    CHECK_EQ(r.get32(kCounter), 1u);
    CHECK(m.cores.was_destroyed(static_cast<u32>(p)));
    CHECK(!ExecTest::program_alive(g_exec, program));
    CHECK_EQ(g_exec.free_bytes(), before);
    // Processor 0 takes the boot task from its own stack.
    CHECK_EQ(g_exec.spawn_native(t_task, run_body, &t_body, 0, false), t_task);
    CHECK(g_exec.yield_in_native());
    CHECK_EQ(m.cores.context_of(0), 0u);
}

// A suspended task on another processor runs nothing more until it is
// resumed, which kicks that processor.
void a_suspended_task_on_another_processor_waits_to_be_resumed() {
    CoresRig m;
    Rig& r = m.r;
    constexpr u32 kCounter = kData + 0x800;
    count_to(r, kSub, kCounter, 5);
    const u32 p_task = start_code(r, "p", kSub);
    const i32 p = slot_of(p_task);
    m.cores.input = true;
    m.cores.on_serialize = [&] { m.cores.run(1); };
    CHECK(g_exec.yield_in_native());
    m.cores.kicks.clear();
    g_exec.request_rescue(Rescue::Suspend, static_cast<u32>(p), p_task);
    g_exec.run_rescue();
    CHECK(slot(p).suspended);
    CHECK(m.cores.kicks_of(0) >= 1);
    CHECK_EQ(r.get32(kCounter), 1u);
    CHECK(m.cores.go(0));
    CHECK(m.cores.halted[0]);
    CHECK_EQ(slot(p).stack_core, 0);
    CHECK_EQ(r.get32(kCounter), 1u);
    CHECK(on_list(r, TaskReady, p_task));
    m.cores.kicks.clear();
    g_exec.request_rescue(Rescue::Resume, static_cast<u32>(p), p_task);
    g_exec.run_rescue();
    CHECK(!slot(p).suspended);
    CHECK(m.cores.kicks_of(0) >= 1);
    CHECK(m.cores.go(0));
    CHECK_EQ(r.get32(kCounter), 5u);
    CHECK_EQ(g_exec.scheduler().find(p_task), -1);
}

// A task suspended during a patch run keeps the others out while it halts:
// they would come into what the patch's caller holds.
void a_task_suspended_in_a_patch_run_keeps_the_others_out() {
    CoresRig m;
    Rig& r = m.r;
    bool looked = false;
    ExecTest::hold_switches(g_exec, 1);
    g_exec.request_rescue(Rescue::Suspend, 0, m.boot);
    // A task this processor could take, were no patch run in the way.
    Body other = [] {};
    start_native(r, "other", other);
    bool ran_suspended = true;
    m.cores.before_halt = [&] {
        CHECK(owner(m, 0));
        CHECK(!m.cores.lock.try_lock(1));
        looked = true;
        g_exec.request_rescue(Rescue::Resume, 0, m.boot);
        m.cores.interrupted = true;
        // The resume is carried out before the task's next block.
        m.cores.on_serialize = [&] { ran_suspended = slot(0).suspended; };
    };
    r.code(kSub, {0x4EF8, 0x0400});
    g_jit.flush();
    CHECK_EQ(r.go(kSub), ExitReason::Halt);
    CHECK(looked);
    CHECK(!ran_suspended);
    CHECK(!slot(0).suspended);
    CHECK(!owner(m, 0));
    ExecTest::hold_switches(g_exec, 0);
}

// A task that waits in a patch run let the others run on. Suspended there and
// then woken, it keeps no one out, and its processor takes what else is ready
// until it is resumed, as one processor would.
void a_task_suspended_while_it_waits_in_a_patch_run_keeps_no_one_out() {
    CoresRig m;
    Rig& r = m.r;
    bool woke = false;
    bool q_woke = false;
    Body q_body = [&] {
        CHECK_EQ(wait_signals(r, 0x20000), ExitReason::Halt);
        q_woke = true;
        CHECK(m.cores.go(1));
    };
    Body p_body = [&] {
        ExecTest::hold_switches(g_exec, 1);  // as in a patch called from C++
        CHECK(m.cores.go(1));                // processor 1 takes the boot task
        CHECK_EQ(wait_signals(r, 0x10000), ExitReason::Halt);
        woke = true;
        ExecTest::hold_switches(g_exec, 0);
        CHECK(m.cores.go(1));
    };
    m.cores.input = true;
    const u32 q_task = start_native(r, "q", q_body);
    CHECK(g_exec.yield_in_native());  // q runs here and waits
    const u32 p_task = start_native(r, "p", p_body);
    const i32 p = slot_of(p_task);
    CHECK(g_exec.yield_in_native());
    CHECK(m.cores.go(0));  // p waits on processor 0
    CHECK(m.cores.halted[0]);
    g_exec.request_rescue(Rescue::Suspend, static_cast<u32>(p), p_task);
    g_exec.run_rescue();
    g_exec.signal_task(p_task, 0x10000);
    m.cores.before_halt = [&] { CHECK(nobody_owns(m)); };
    CHECK(m.cores.go(0));  // p is Ready and suspended: processor 0 halts again
    CHECK(m.cores.halted[0]);
    CHECK(!m.cores.before_halt);
    CHECK(nobody_owns(m));
    CHECK(lets_in(m, 0));
    CHECK(!woke);
    g_exec.signal_task(q_task, 0x20000);
    CHECK(m.cores.go(0));  // processor 0 takes q
    CHECK(q_woke);
    CHECK(!woke);
    g_exec.request_rescue(Rescue::Resume, static_cast<u32>(p), p_task);
    g_exec.run_rescue();
    CHECK(m.cores.go(0));  // q ends there, and p goes on
    CHECK(woke);
}

// Ending a task's children on other processors pauses them first.
void ending_children_on_other_processors_pauses_them_first() {
    CoresRig m;
    Rig& r = m.r;
    constexpr u32 kCounter = kData + 0x800;
    count_to(r, kSub, kCounter, 1000000);
    const u32 p_task = start_code(r, "child", kSub);
    const i32 p = slot_of(p_task);
    m.cores.on_serialize = [&] { m.cores.run(1); };
    CHECK(g_exec.yield_in_native());
    g_exec.end_child_tasks();
    CHECK(logged("exec: ended task child"));
    CHECK_EQ(slot(p).state, TaskState::Removed);
    CHECK(!m.cores.was_destroyed(static_cast<u32>(p)));
    CHECK_EQ(r.get32(kCounter), 1u);
    CHECK(m.cores.go(0));
    CHECK_EQ(r.get32(kCounter), 1u);
}

// end_child_tasks away from the boot task, which another processor has, wakes
// it there and leaves this processor its own task.
void ending_children_leaves_the_boot_task_to_its_processor() {
    CoresRig m;
    Rig& r = m.r;
    u32 d_task = 0;
    Body d_body = [&] {
        CHECK(m.cores.go(1));  // processor 1 takes the boot task, which waits
        CHECK(m.cores.halted[1]);
        m.cores.kicks.clear();
        g_exec.end_child_tasks();
        CHECK_EQ(g_exec.this_task(), d_task);
        CHECK_EQ(find_task(r), d_task);
        CHECK_EQ(slot(0).state, TaskState::Ready);
        CHECK_EQ(slot(0).stack_core, 1);
        CHECK(m.cores.kicks_of(1) >= 1);
        // Naming the boot task anew leaves this processor its task.
        const u32 other = new_task(r, "other", 0);
        g_exec.set_this_task(other);
        CHECK_EQ(g_exec.this_task(), d_task);
        CHECK_EQ(read_exec_base(r, ThisTask, false), d_task);
        CHECK_EQ(slot(0).task_addr, other);
        g_exec.set_this_task(m.boot);
        g_exec.signal_task(m.boot, 0x10000);
        CHECK(m.cores.go(1));
    };
    m.cores.input = true;
    d_task = new_task(r, "detached", 0);
    CHECK_EQ(g_exec.spawn_native(d_task, run_body, &d_body, 0, true), d_task);
    CHECK(g_exec.yield_in_native());
    CHECK_EQ(wait_signals(r, 0x10000), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x10000u);
}

// A library's Open, Close, Expunge and init run as under Forbid; BeginIO does
// not.
void library_open_close_expunge_and_init_run_as_under_forbid() {
    CoresRig m;
    Rig& r = m.r;
    struct Probe {
        CoresRig* m;
        std::vector<std::pair<const char*, bool>> seen;
    } probe{&m, {}};
    const NativeVector vectors[] = {
        {[](void* ctx, Machine& mm) {
             Probe& p = *static_cast<Probe*>(ctx);
             p.seen.emplace_back("open", owner(*p.m, 0));
             native::set_result(mm, mm.cpu.a[6]);
         },
         "Open"},
        {[](void* ctx, Machine& mm) {
             Probe& p = *static_cast<Probe*>(ctx);
             p.seen.emplace_back("close", owner(*p.m, 0));
             native::set_result(mm, 0);
         },
         "Close"},
        {[](void* ctx, Machine& mm) {
             Probe& p = *static_cast<Probe*>(ctx);
             p.seen.emplace_back("expunge", owner(*p.m, 0));
             native::set_result(mm, 0);
         },
         "Expunge"},
        {nullptr, "Reserved"},
        {[](void* ctx, Machine&) {
             Probe& p = *static_cast<Probe*>(ctx);
             p.seen.emplace_back("beginio", owner(*p.m, 0));
         },
         "BeginIO"},
    };
    CHECK(g_exec.make_native_library("probe.library", 1, vectors, 3, &probe) != 0);
    CHECK(g_exec.make_native_device("probe.device", 1, vectors, 5, &probe) != 0);
    const u32 library = g_exec.open_library("probe.library", 0);
    CHECK(library != 0);
    g_exec.close_library(library);
    const u32 name = r.str(kData + 0x600, "probe.device");
    const u32 io = kData + 0x700;
    r.cpu().a[0] = name;
    r.cpu().a[1] = io;
    r.cpu().d[0] = 0;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::OpenDevice), ExitReason::Halt);
    const u32 device = r.get32(io + io_Device);
    r.cpu().a[1] = io;
    CHECK_EQ(r.exec(exec_lvo::SendIO), ExitReason::Halt);
    r.cpu().a[1] = io;
    CHECK_EQ(r.exec(exec_lvo::CloseDevice), ExitReason::Halt);
    r.cpu().a[1] = device;
    CHECK_EQ(r.exec(exec_lvo::RemDevice), ExitReason::Halt);
    // A resident whose init is the probe.
    const u16 id = g_jit.add_native(
        [](void* ctx, Machine& mm) {
            Probe& p = *static_cast<Probe*>(ctx);
            p.seen.emplace_back("init", owner(*p.m, 0));
            native::set_result(mm, 0);
        },
        &probe, "init");
    const u32 resident = kData + 0x900;
    r.code(kSub, {static_cast<u16>(0xA000 | id), 0x4E75});
    g_jit.flush();
    r.put16(resident + RT_MATCHWORD, RTC_MATCHWORD);
    r.put32(resident + RT_MATCHTAG, resident);
    r.put8(resident + RT_FLAGS, 0);
    r.put32(resident + RT_INIT, kSub);
    r.cpu().a[1] = resident;
    r.cpu().d[1] = 0;
    CHECK_EQ(r.exec(exec_lvo::InitResident), ExitReason::Halt);
    CHECK_EQ(probe.seen.size(), 7u);
    const char* const order[] = {"open", "close", "open", "beginio", "close", "expunge", "init"};
    for (u32 i = 0; i < 7; ++i) {
        CHECK(std::string(probe.seen[i].first) == order[i]);
        CHECK_EQ(probe.seen[i].second, std::string(order[i]) != "beginio");
    }
    CHECK(!owner(m, 0));
}

// A higher task a library's Open wakes does not take over before the Open
// ends. One that waits in its Open keeps no one out while it waits, and takes
// its Forbid up again.
void an_open_keeps_its_forbid_to_itself() {
    CoresRig m;
    Rig& r = m.r;
    struct Opening {
        CoresRig* m;
        u32 high;
        std::string order;
    } opening{&m, 0, {}};
    const NativeVector wakes[] = {{[](void* ctx, Machine& mm) {
                                       Opening& o = *static_cast<Opening*>(ctx);
                                       g_exec.signal_task(o.high, 0x10000);
                                       o.order += 'n';
                                       native::set_result(mm, mm.cpu.a[6]);
                                   },
                                   "Open"}};
    const NativeVector waits[] = {{[](void* ctx, Machine& mm) {
                                       Opening& o = *static_cast<Opening*>(ctx);
                                       CHECK(owner(*o.m, 0));
                                       CHECK_EQ(from_cpp(exec_lvo::Wait, SIGBREAKF_CTRL_C),
                                                SIGBREAKF_CTRL_C);
                                       CHECK(owner(*o.m, 0));
                                       native::set_result(mm, mm.cpu.a[6]);
                                   },
                                   "Open"}};
    CHECK(g_exec.make_native_library("wakes.library", 1, wakes, 1, &opening) != 0);
    CHECK(g_exec.make_native_library("waits.library", 1, waits, 1, &opening) != 0);
    Body high_body = [&] {
        wait_signals(r, 0x10000);
        opening.order += 'h';
    };
    Body waker_body = [&] {
        CHECK(nobody_owns(m));
        g_exec.signal_task(m.boot, SIGBREAKF_CTRL_C);
    };
    opening.high = start_native(r, "high", high_body, 5);
    CHECK(g_exec.yield_in_native());  // it runs and waits
    CHECK(g_exec.open_library("wakes.library", 0) != 0);
    opening.order += 'o';
    r.code(kSub, {0x4EF8, 0x0400});
    g_jit.flush();
    CHECK_EQ(r.go(kSub), ExitReason::Halt);
    CHECK(opening.order == "noh");
    start_native(r, "waker", waker_body, -1);
    CHECK(g_exec.open_library("waits.library", 0) != 0);
    CHECK(nobody_owns(m));
}

// No processor polls while another is in a Forbid: it waits for the lock.
void no_processor_polls_during_a_forbid() {
    CoresRig m;
    Rig& r = m.r;
    Body w_body = [&] {
        CHECK(m.cores.go(1));
        wait_signals(r, 0x10000);
    };
    m.cores.input = true;
    start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());
    CHECK(m.cores.go(0));  // w waits and halts on processor 0
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    const u32 polls = m.cores.polls[0];
    CHECK(m.cores.go(0));  // an interrupt: processor 0 comes for the lock
    CHECK_EQ(m.cores.polls[0], polls);
    CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);
    CHECK(m.cores.go(0));
    CHECK(m.cores.polls[0] > polls);
}

// idle_unlocked halts the processor with the lock dropped, and goes on with
// its task, which stays its own.
void idle_unlocked_drops_the_lock_around_the_halt() {
    CoresRig m;
    Rig& r = m.r;
    bool looked = false;
    m.cores.before_halt = [&] {
        CHECK(!m.cores.lock.held_by(0));
        CHECK(m.cores.lock.try_lock(1));  // Forbid given up meanwhile
        m.cores.lock.unlock();
        CHECK_EQ(slot(0).state, TaskState::Ready);
        CHECK_EQ(slot(0).stack_core, 0);
        looked = true;
        g_exec.request_rescue(Rescue::Suspend, 0, m.boot);
        g_exec.request_rescue(Rescue::Resume, 0, m.boot);
        m.cores.interrupted = true;
    };
    from_cpp(exec_lvo::Forbid);
    CHECK(g_exec.idle_unlocked());
    CHECK(!ExecTest::rescue_pending(g_exec));  // carried out after the halt
    CHECK(looked);
    CHECK(m.cores.lock.held_by(0));
    CHECK(owner(m, 0));
    from_cpp(exec_lvo::Permit);
    CHECK_EQ(slot(0).state, TaskState::Running);
    CHECK_EQ(r.get8(m.boot + TC_STATE), TS_RUN);
    CHECK_EQ(find_task(r), m.boot);
}

// The boot task's key wait looks after the timers, which a halted processor
// other than the first leaves to the first.
void idle_unlocked_expires_the_timers() {
    CoresRig m;
    Rig& r = m.r;
    m.cores.now_us = 1;  // 0 is no clock
    Body w_body = [&] {
        g_exec.sleep_us(1000);
        check::fail(__FILE__, __LINE__, "the sleeper ran");
    };
    const u32 w_task = start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());
    CHECK_EQ(slot(slot_of(w_task)).state, TaskState::Waiting);
    m.cores.before_halt = [&] {
        m.cores.now_us += 2000;
        m.cores.interrupted = true;
    };
    CHECK(g_exec.idle_unlocked());
    CHECK_EQ(slot(slot_of(w_task)).state, TaskState::Ready);
}

// A halt that only a kick ends needs no tick: it is slowed once for the whole of
// it, through every other interrupt, and has its rate again before the
// processor takes the lock. The first processor's tick stays.
void a_halt_until_a_kick_has_a_slow_tick() {
    CoresRig m;
    Rig& r = m.r;
    m.cores.input = true;
    Body w_body = [&] {
        CHECK(m.cores.go(1));  // the kicked processor takes the boot task
        check::fail(__FILE__, __LINE__, "the boot task gave its processor back");
    };
    CHECK(m.cores.go(1));  // takes nothing, and halts
    CHECK(m.cores.halted[1]);
    CHECK(m.cores.slow[1]);
    for (u32 interrupt = 0; interrupt < 3; ++interrupt) {
        CHECK(m.cores.go(1));
        CHECK(m.cores.slow[1]);
    }
    CHECK_EQ(m.cores.slowings[1], 1u);
    CHECK_EQ(m.cores.slow_halts[1], m.cores.halts[1]);
    start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());
    CHECK_EQ(t_core, 1u);
    CHECK(!m.cores.slow[1]);
    CHECK_EQ(m.cores.slowings[0], 0u);
}

// The first processor's tick comes slow while every processor waits and the
// host lets it, and has its rate again before it takes the lock.
void the_first_processor_slows_with_every_processor_idle() {
    CoresRig m;
    m.cores.may_slow = [](bool all_idle) { return all_idle; };
    CHECK(m.cores.go(1));  // takes nothing, and halts for a kick
    CHECK(m.cores.halted[1]);
    CHECK(m.cores.slow[1]);
    CHECK_EQ(m.cores.slow_asks, 0u);  // the others take their own rate

    bool all_idle_seen = false;
    m.cores.before_halt = [&] {
        CHECK_EQ(t_core, 0u);
        CHECK(m.cores.slow[0]);
        all_idle_seen = m.cores.last_all_idle;
        m.cores.interrupted = true;
    };
    CHECK(g_exec.idle_unlocked());
    CHECK(all_idle_seen);
    CHECK_EQ(m.cores.slow_asks, 1u);
    CHECK(!m.cores.slow[0]);
    CHECK_EQ(m.cores.slowings[0], 1u);
}

// A processor still at work keeps the first one's tick at its normal rate.
void the_first_processor_keeps_its_tick_while_another_works() {
    CoresRig m;
    m.cores.may_slow = [](bool all_idle) { return all_idle; };
    m.cores.before_halt = [&] { m.cores.interrupted = true; };
    CHECK(g_exec.idle_unlocked());
    CHECK_EQ(m.cores.slow_asks, 1u);
    CHECK(!m.cores.last_all_idle);
    CHECK_EQ(m.cores.slowings[0], 0u);
}

// The host decides: with every processor idle it may still keep the tick for
// what only it looks after.
void the_first_processor_keeps_its_tick_when_the_host_says_so() {
    CoresRig m;
    m.cores.may_slow = [](bool) { return false; };
    CHECK(m.cores.go(1));
    CHECK(m.cores.slow[1]);
    m.cores.before_halt = [&] { m.cores.interrupted = true; };
    CHECK(g_exec.idle_unlocked());
    CHECK(m.cores.last_all_idle);
    CHECK_EQ(m.cores.slowings[0], 0u);
}

// A kick between the processor's last look and its halt ends the halt, and the
// tick has its rate again.
void a_kick_as_the_tick_slows_leaves_it_normal() {
    CoresRig m;
    m.cores.input = true;
    m.cores.before_halt = [&] {
        CHECK(m.cores.slow[1]);
        ExecTest::kick(g_exec, 1);
    };
    CHECK(m.cores.go(1));  // the kicked halt, then one that stays
    CHECK_EQ(m.cores.halts[1], 2u);
    CHECK_EQ(m.cores.slowings[1], 2u);
}

// Where no input can come, a processor looks around at every interrupt, with its
// normal tick while it does.
void a_slow_halt_with_no_input_to_come_ends_at_an_interrupt() {
    CoresRig m;
    m.cores.input = true;
    CHECK(m.cores.go(1));
    CHECK(m.cores.slow[1]);
    m.cores.input = false;
    const u32 polls = m.cores.polls[1];
    CHECK(m.cores.go(1));
    CHECK_EQ(m.cores.polls[1], polls + 1);
}

// With input to wake them, the processors other than the first stay halted
// through their interrupts, without the lock, until they are kicked. The first
// looks around at every interrupt.
void an_idle_processor_stays_halted_until_kicked() {
    CoresRig m;
    Rig& r = m.r;
    m.cores.input = true;
    Body w_body = [&] {
        CHECK_EQ(m.cores.kicks_of(1), 1u);  // the boot task is left for it
        CHECK(m.cores.go(1));
        check::fail(__FILE__, __LINE__, "the boot task gave its processor back");
    };
    CHECK(m.cores.go(1));  // takes nothing, and halts
    CHECK(m.cores.halted[1]);
    const u64 takes = g_exec.lock_stats().takes;
    const u32 halts = m.cores.halts[1];
    const u32 polls = m.cores.polls[1];
    for (u32 tick = 0; tick < 3; ++tick) {
        CHECK(m.cores.go(1));
    }
    // Only processor 0 took the lock, as it went on after each.
    CHECK_EQ(g_exec.lock_stats().takes, takes + 3);
    CHECK_EQ(m.cores.halts[1], halts + 3);
    CHECK_EQ(m.cores.polls[1], polls);
    // A kick ends the halt.
    m.cores.kicks.clear();
    start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());
    CHECK_EQ(t_core, 1u);
    CHECK_EQ(slot(0).core, 1);
}

void run_a_block(Rig& r);

// A processor that halts as the owner, as one held in a patch run does, looks
// around at every interrupt: no other can carry out what is asked meanwhile.
void an_idle_owner_looks_around_at_every_interrupt() {
    CoresRig m;
    Rig& r = m.r;
    m.cores.input = true;
    bool looked = false;
    Body w_body = [&] {
        CHECK(m.cores.go(1));  // processor 1 takes the boot task
        check::fail(__FILE__, __LINE__, "the held task gave this processor back");
    };
    start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());
    // On processor 1.
    CHECK_EQ(t_core, 1u);
    ExecTest::hold_switches(g_exec, 1);
    g_exec.request_rescue(Rescue::Suspend, 0, m.boot);
    m.cores.before_halt = [&] {
        CHECK(owner(m, 1));
        // Asked as by the monitor's interrupt, which kicks nobody.
        g_exec.set_rescue_source(
            [](void* ctx) {
                if (!std::exchange(*static_cast<bool*>(ctx), true)) {
                    g_exec.request_rescue(Rescue::Resume, 0, g_exec.scheduler().slot(0).task_addr);
                }
            },
            &looked);
        m.cores.interrupted = true;
    };
    run_a_block(r);
    g_exec.set_rescue_source(nullptr, nullptr);
    CHECK(looked);
    CHECK_EQ(t_core, 1u);
    CHECK(!slot(0).suspended);
    CHECK_EQ(m.cores.slowings[1], 0u);  // it needs every tick
    ExecTest::hold_switches(g_exec, 0);
}

// A processor held with a task that waited in a patch run owns nothing, and may
// resume that task itself, which nobody kicks it for: it comes back from its
// halt at the next interrupt.
void a_held_processor_looks_around_at_every_interrupt() {
    CoresRig m;
    Rig& r = m.r;
    m.cores.input = true;
    bool went_on = false;
    Body w_body = [&] {
        CHECK(m.cores.go(1));  // processor 1 takes the boot task, which is held
        CHECK(m.cores.halted[1]);
        CHECK(!slot(0).suspended);
        CHECK(m.cores.go(1));  // an interrupt, and no kick
        if (!went_on) {
            check::fail(__FILE__, __LINE__, "the held processor halted on");
            ExecTest::kick(g_exec, 1);
            CHECK(m.cores.go(1));
        }
    };
    start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());
    // On processor 1.
    CHECK_EQ(t_core, 1u);
    ExecTest::hold_switches(g_exec, 1);
    g_exec.request_rescue(Rescue::Suspend, 0, m.boot);
    m.cores.interrupted = true;  // the halt that finds the task suspended
    m.cores.on_poll = [&] {
        CHECK(!owner(m, 1));
        g_exec.request_rescue(Rescue::Resume, 0, m.boot);
        g_exec.run_rescue();
    };
    CHECK(g_exec.idle_unlocked());
    went_on = true;
    CHECK_EQ(t_core, 1u);
    CHECK_EQ(slot(0).state, TaskState::Running);
    CHECK_EQ(m.cores.slowings[1], 0u);  // it needs every tick
    ExecTest::hold_switches(g_exec, 0);
}

// A task any processor may take wakes one that would take it, not one that is
// held with a task of its own.
void a_held_processor_is_not_kicked_for_a_task_it_cannot_take() {
    CoresRig m(3);
    Rig& r = m.r;
    m.cores.input = true;
    Body u_body = [&] {
        wait_signals(r, 0x10000);
        check::fail(__FILE__, __LINE__, "u went on");
    };
    const u32 u_task = start_native(r, "u", u_body);
    CHECK(g_exec.yield_in_native());  // u waits, and any processor may take it
    Body w_body = [&] {
        CHECK(m.cores.go(1));  // processor 1 takes the boot task, which is held
        CHECK(m.cores.go(2));  // processor 2 finds nothing, and halts
        CHECK(slot(0).suspended);
        CHECK(m.cores.halted[1] && m.cores.halted[2]);
        m.cores.kicks.clear();
        g_exec.signal_task(u_task, 0x10000);
        CHECK_EQ(m.cores.kicks_of(1), 0u);
        CHECK_EQ(m.cores.kicks_of(2), 1u);
        g_exec.request_rescue(Rescue::Resume, 0, m.boot);
        g_exec.run_rescue();
        CHECK(m.cores.go(1));
    };
    start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());
    // On processor 1.
    CHECK_EQ(t_core, 1u);
    ExecTest::hold_switches(g_exec, 1);
    g_exec.request_rescue(Rescue::Suspend, 0, m.boot);
    m.cores.interrupted = true;
    CHECK(g_exec.idle_unlocked());
    CHECK_EQ(t_core, 1u);
    CHECK(!slot(0).suspended);
    ExecTest::hold_switches(g_exec, 0);
}

// A yield at the end of a slice carries out what the poll asked: a task
// suspended there goes no further until it is resumed.
void a_task_suspended_by_a_yields_poll_waits_to_be_resumed() {
    CoresRig m;
    m.cores.input = true;
    bool resumed = false;
    m.cores.slice_ended[0] = true;
    m.cores.on_poll = [&] {
        g_exec.request_rescue(Rescue::Suspend, 0, m.boot);
        g_exec.run_rescue();
        m.cores.before_halt = [&] {
            resumed = true;
            g_exec.request_rescue(Rescue::Resume, 0, m.boot);
            m.cores.interrupted = true;
        };
    };
    CHECK(!g_exec.yield_in_native());
    CHECK(resumed);
    CHECK(!slot(0).suspended);
    CHECK_EQ(slot(0).state, TaskState::Running);
}

// A wait of the system's own: Ctrl+C neither ends it nor is taken, a signal of
// its mask and its time do, and an exit left from an earlier run stays. Nothing
// waits where the running task cannot block.
void a_quiet_wait_ends_with_its_signals_or_its_time() {
    CoresRig m;
    Rig& r = m.r;
    m.cores.input = true;
    m.cores.now_us = 1;  // 0 is no clock
    const auto received = [&](u32 task) { return r.get32(task + TC_SIGRECVD); };

    Body boot_waker = [&] {
        g_exec.signal_task(m.boot, SIGBREAKF_CTRL_C);
        CHECK_EQ(slot(0).state, TaskState::Waiting);
        CHECK_EQ(r.get8(m.boot + TC_STATE), TS_WAIT);
        g_exec.signal_task(m.boot, SIGF_SINGLE);
    };
    start_native(r, "w", boot_waker);
    r.cpu().exit = ExitReason::Break;
    CHECK(g_exec.await_signals(SIGF_SINGLE, ~u64(0)));
    CHECK_EQ(r.cpu().exit, ExitReason::Break);
    r.cpu().exit = ExitReason::None;
    CHECK_EQ(received(m.boot) & (SIGBREAKF_CTRL_C | SIGF_SINGLE), SIGBREAKF_CTRL_C);
    CHECK(!logged_containing("Ctrl+C"));
    CHECK_EQ(slot(0).state, TaskState::Running);

    u32 q_task = 0;
    bool woke = false;
    Body q_body = [&] {
        g_exec.signal_task(q_task, SIGBREAKF_CTRL_C);
        CHECK(g_exec.await_signals(SIGF_SINGLE, ~u64(0)));
        CHECK_EQ(r.cpu().exit, ExitReason::None);
        CHECK((received(q_task) & SIGBREAKF_CTRL_C) != 0);
        woke = true;
    };
    q_task = start_native(r, "q", q_body);
    CHECK(g_exec.yield_in_native());
    CHECK_EQ(slot(slot_of(q_task)).state, TaskState::Waiting);
    g_exec.signal_task(q_task, SIGBREAKF_CTRL_C);
    CHECK_EQ(slot(slot_of(q_task)).state, TaskState::Waiting);
    g_exec.signal_task(q_task, SIGF_SINGLE);
    CHECK(g_exec.yield_in_native());
    CHECK(woke);

    // Its time ends it too.
    r.put32(m.boot + TC_SIGRECVD, 0);
    m.cores.before_halt = [&] {
        m.cores.now_us += 2000;
        m.cores.interrupted = true;
    };
    CHECK(g_exec.await_signals(SIGF_SINGLE, 1000));
    CHECK_EQ(slot(0).state, TaskState::Running);

    ExecTest::hold_switches(g_exec, 1);
    CHECK(!g_exec.await_signals(SIGF_SINGLE, 1000));
    ExecTest::hold_switches(g_exec, 0);
}

// A wait inside a library call: wake_native ends it, as do a signal of its
// mask and its time. The signals stay pending.
void a_native_wait_ends_when_woken_or_signalled() {
    CoresRig m;
    Rig& r = m.r;
    m.cores.input = true;
    m.cores.now_us = 1;
    constexpr u32 kBit = 1u << 20;
    const auto received = [&](u32 task) { return r.get32(task + TC_SIGRECVD); };

    u32 q_task = 0;
    u32 waits = 0;
    NativeWait first;
    NativeWait second;
    Body q_body = [&] {
        CHECK(g_exec.wait_native(kBit, ~u64(0), first));
        ++waits;
        CHECK(g_exec.wait_native(kBit, ~u64(0), second));
        ++waits;
    };
    q_task = start_native(r, "q", q_body);
    CHECK(g_exec.yield_in_native());
    CHECK_EQ(slot(slot_of(q_task)).state, TaskState::Waiting);
    CHECK_EQ(waits, 0u);

    // Ctrl+C is not in the mask: it neither ends the wait nor the run.
    g_exec.signal_task(q_task, SIGBREAKF_CTRL_C);
    CHECK_EQ(slot(slot_of(q_task)).state, TaskState::Waiting);

    g_exec.wake_native(q_task);
    CHECK(g_exec.yield_in_native());
    CHECK_EQ(waits, 1u);
    CHECK(first.woken);
    CHECK(!first.timed_out);
    CHECK_EQ(first.signals, 0u);
    CHECK_EQ(r.cpu().exit, ExitReason::None);
    CHECK((received(q_task) & SIGBREAKF_CTRL_C) != 0);
    CHECK_EQ(slot(slot_of(q_task)).state, TaskState::Waiting);

    g_exec.signal_task(q_task, kBit);
    CHECK(g_exec.yield_in_native());
    CHECK_EQ(waits, 2u);
    CHECK(!second.woken);
    CHECK(!second.timed_out);
    CHECK_EQ(second.signals, kBit);
}

// A wake that comes before the wait is kept for it, once. Pending signals of
// the mask, Ctrl+C among them when asked for, end a wait at once.
void a_wake_before_a_native_wait_is_kept() {
    CoresRig m;
    Rig& r = m.r;
    m.cores.input = true;
    m.cores.now_us = 1;
    NativeWait got;

    g_exec.wake_native(0x00FFFFF0);  // no task there
    g_exec.wake_native(m.boot);
    CHECK(g_exec.wait_native(0, ~u64(0), got));
    CHECK(got.woken);

    m.cores.before_halt = [&] {
        m.cores.now_us += 10000;
        m.cores.interrupted = true;
    };
    CHECK(g_exec.wait_native(0, 5000, got));
    CHECK(got.timed_out);
    CHECK(!got.woken);
    CHECK_EQ(slot(0).state, TaskState::Running);

    r.put32(m.boot + TC_SIGRECVD, SIGBREAKF_CTRL_C);
    CHECK(g_exec.wait_native(SIGBREAKF_CTRL_C, ~u64(0), got));
    CHECK_EQ(got.signals, SIGBREAKF_CTRL_C);
    CHECK_EQ(r.get32(m.boot + TC_SIGRECVD), SIGBREAKF_CTRL_C);
    CHECK_EQ(r.cpu().exit, ExitReason::None);

    // Nothing waits where the running task cannot block.
    ExecTest::hold_switches(g_exec, 1);
    CHECK(!g_exec.wait_native(0, 1000, got));
    CHECK(!got.timed_out);
    ExecTest::hold_switches(g_exec, 0);
}

// The monitor's End reaches a boot task that waits quietly while another task
// has its processor: it wakes, to find its code stopped.
void an_end_wakes_a_boot_task_that_waits_quietly() {
    CoresRig m;
    Rig& r = m.r;
    m.cores.input = true;
    m.cores.now_us = 1;
    const u16 wait = g_jit.add_native(
        [](void*, Machine&) { (void)g_exec.await_signals(SIGF_SINGLE, ~u64(0)); }, nullptr,
        "wait");
    r.code(kSub, {static_cast<u16>(0xA000 | wait), 0x60FC});
    g_jit.flush();
    bool ended = false;
    Body s_body = [&] {
        CHECK_EQ(slot(0).state, TaskState::Waiting);
        g_exec.request_rescue(Rescue::End, 0, m.boot);
        g_exec.run_rescue();
        ended = slot(0).state == TaskState::Ready;
        if (!ended) {
            g_exec.signal_task(m.boot, SIGF_SINGLE);  // so the test goes on
        }
    };
    start_native(r, "s", s_body);
    CHECK_EQ(g_jit.call_guest(kSub, 1000), ExitReason::Stopped);
    r.cpu().exit = ExitReason::None;
    CHECK(ended);
}

// A sleeping task halts on its processor and wakes when any processor finds its
// time up.
void a_sleep_ends_when_any_processor_finds_it_over() {
    CoresRig m;
    Rig& r = m.r;
    bool woke = false;
    Body w_body = [&] {
        CHECK(m.cores.go(1));
        g_exec.sleep_us(1000);
        woke = true;
        CHECK(m.cores.go(1));
    };
    m.cores.input = true;
    start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());
    CHECK(m.cores.go(0));
    CHECK(m.cores.halted[0]);
    m.cores.kicks.clear();
    m.cores.now_us = 2000;
    g_exec.expire_timers();
    CHECK_EQ(m.cores.kicks_of(0), 1u);
    CHECK(m.cores.go(0));
    CHECK(woke);
}

// A semaphore one processor's task holds makes another's wait, and releasing
// it hands it over and wakes that processor.
void a_semaphore_passes_between_processors() {
    CoresRig m;
    Rig& r = m.r;
    constexpr u32 kSem = kData + 0x600;
    bool got = false;
    u32 w_task = 0;
    Body w_body = [&] {
        CHECK(m.cores.go(1));
        r.cpu().a[0] = kSem;
        CHECK_EQ(r.exec(exec_lvo::ObtainSemaphore), ExitReason::Halt);
        CHECK_EQ(r.get32(kSem + SS_OWNER), w_task);
        got = true;
        CHECK(m.cores.go(1));
    };
    m.cores.input = true;
    r.cpu().a[0] = kSem;
    CHECK_EQ(r.exec(exec_lvo::InitSemaphore), ExitReason::Halt);
    r.cpu().a[0] = kSem;
    CHECK_EQ(r.exec(exec_lvo::ObtainSemaphore), ExitReason::Halt);
    w_task = start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());
    CHECK(m.cores.go(0));
    CHECK(m.cores.halted[0]);
    CHECK(!got);
    m.cores.kicks.clear();
    r.cpu().a[0] = kSem;
    CHECK_EQ(r.exec(exec_lvo::ReleaseSemaphore), ExitReason::Halt);
    CHECK_EQ(m.cores.kicks_of(0), 1u);
    CHECK(m.cores.go(0));
    CHECK(got);
}

// --- requests of the monitor ----------------------------------------------

// A request made while an earlier one is carried out, as by the monitor's
// interrupt in the wait for another processor, is kept for the next time.
void a_request_made_while_one_is_carried_out_is_kept() {
    CoresRig m;
    Rig& r = m.r;
    constexpr u32 kCounter = kData + 0x800;
    count_to(r, kSub, kCounter, 1000000);
    const u32 p_task = start_code(r, "p", kSub);
    Body none = [] {};
    const u32 q_task = start_native(r, "q", none, -1);
    const i32 p = slot_of(p_task);
    const i32 q = slot_of(q_task);
    m.cores.on_serialize = [&] { m.cores.run(1); };
    CHECK(g_exec.yield_in_native());  // p counts on processor 0
    g_exec.request_rescue(Rescue::Suspend, static_cast<u32>(p), p_task);
    bool interrupted = false;
    m.cores.on_relax = [&] {
        interrupted = true;
        g_exec.request_rescue(Rescue::Suspend, static_cast<u32>(q), q_task);
    };
    g_exec.run_rescue();
    CHECK(interrupted);
    CHECK(slot(p).suspended);
    CHECK(!slot(q).suspended);
    CHECK(ExecTest::rescue_pending(g_exec));
    g_exec.run_rescue();
    CHECK(slot(q).suspended);
    CHECK(!ExecTest::rescue_pending(g_exec));
}

// An End left for the processor a task halts on does not take the place of a
// request made meanwhile.
void a_newer_request_replaces_one_left_for_another_processor() {
    CoresRig m(3);
    Rig& r = m.r;
    constexpr u32 kCounter = kData + 0x800;
    count_to(r, kSub, kCounter, 1000000);
    u32 p_task = 0;
    Body none = [] {};
    Body s_body = [&] {
        CHECK(m.cores.go(1));  // processor 1 takes the boot task
        wait_signals(r, 0x10000);
        check::fail(__FILE__, __LINE__, "the shell's wait ended");
    };
    m.cores.input = true;
    const u32 s_task = start_native(r, "shell", s_body);
    CHECK(g_exec.yield_in_native());
    CHECK(m.cores.go(0));  // s waits on processor 0
    CHECK(m.cores.halted[0]);
    p_task = start_code(r, "p", kSub);
    const u32 q_task = start_native(r, "q", none, -1);
    m.cores.on_serialize = [&] { m.cores.run(2); };
    // p counts on processor 1, and processor 2 takes the boot task.
    CHECK(g_exec.yield_in_native());
    CHECK_EQ(m.cores.context_of(1), static_cast<u32>(slot_of(p_task)));
    CHECK(g_jit.in_translated_code(1));
    const i32 s = slot_of(s_task);
    const i32 q = slot_of(q_task);
    g_exec.request_rescue(Rescue::End, static_cast<u32>(s), s_task);
    bool interrupted = false;
    m.cores.on_relax = [&] {
        interrupted = true;
        g_exec.request_rescue(Rescue::Suspend, static_cast<u32>(q), q_task);
    };
    g_exec.run_rescue();
    CHECK(interrupted);
    CHECK(ExecTest::rescue_pending(g_exec));
    g_exec.run_rescue();
    CHECK(slot(q).suspended);
    CHECK(!ExecTest::rescue_pending(g_exec));
    CHECK(!ExecTest::task_stop(g_exec, s));
}

// The translator reads the host's clock while it waits for a processor to
// leave translated code, and reports one that does not.
void a_processor_that_stays_in_translated_code_is_reported() {
    CoresRig m;
    Rig& r = m.r;
    constexpr u32 kCounter = kData + 0x800;
    count_to(r, kSub, kCounter, 1000000);
    const u32 p_task = start_code(r, "p", kSub);
    m.cores.on_serialize = [&] { m.cores.run(1); };
    CHECK(g_exec.yield_in_native());  // p counts on processor 0
    CHECK(g_jit.in_translated_code(0));
    m.cores.turn_us = 1000;
    g_exec.request_rescue(Rescue::Suspend, static_cast<u32>(slot_of(p_task)), p_task);
    g_exec.run_rescue();
    CHECK_EQ(m.cores.unanswered.size(), 1u);
    CHECK(!m.cores.unanswered.empty() && m.cores.unanswered[0] == 0u);
    CHECK(slot(slot_of(p_task)).suspended);
}

// --- what a removed task calls --------------------------------------------

// What a native task may call after another processor removed it.
enum class Late {
    WaitFor,
    AllocSignal,
    FreeSignal,
    Signal,
    SignalCurrentTask,
    ResetTaskState,
    ResetTaskSignals,
    ResetNestCounts,
    CreatePort,
    DeletePort,
    PutMsg,
    GetMsg,
    ReplyMsg,
    TimerReply,
    BeginProgram,
    EndProgram,
    DetachTasks,
    EndTasks,
    EndChildTasks,
    StopCode,
    LetRun,
    AddTask,
    SpawnNative,
    Vector,
    Count
};

// A call of a native task another processor removed writes nothing: the task is
// left for good first, as its memory may be someone else's by then.
void a_removed_native_task_writes_nothing(Late late) {
    CoresRig m;
    Rig& r = m.r;
    Body none = [] {};
    const u32 child = start_native(r, "child", none, -1);
    const u32 spare = new_task(r, "spare", -1);
    const u32 port = g_exec.create_port();
    const u32 queued = g_exec.raw_alloc(MN_SIZE, MEMF_PUBLIC | MEMF_CLEAR);
    const u32 message = g_exec.raw_alloc(MN_SIZE, MEMF_PUBLIC | MEMF_CLEAR);
    const u32 answer = g_exec.raw_alloc(MN_SIZE, MEMF_PUBLIC | MEMF_CLEAR);
    r.put32(answer + mn_ReplyPort, port);
    CHECK(g_exec.post_message(port, queued));
    const u32 program = g_exec.begin_program(m.boot, 0x1000 >> 2, true);
    CHECK(program != 0);

    u32 w_task = 0;
    u32 own_port = 0;
    i32 w = -1;
    const i32 c = slot_of(child);
    // What the call may write, which is not the task's own.
    const auto others = [&] {
        u32 tasks = 0;
        for (u32 i = 0; i < 8; ++i) {
            if (static_cast<i32>(i) != w) {
                tasks |= static_cast<u32>(slot(static_cast<i32>(i)).state) << (3 * i);
            }
        }
        return std::vector<u32>{r.get32(m.boot + TC_SIGALLOC),
                                r.get32(m.boot + TC_SIGRECVD),
                                r.get32(port + mp_MsgList + LH_HEAD),
                                r.get32(port + mp_MsgList + LH_TAILPRED),
                                r.get8(message + LN_TYPE),
                                r.get8(answer + LN_TYPE),
                                g_exec.free_bytes(),
                                tasks,
                                ExecTest::task_program(g_exec, c),
                                ExecTest::task_detached(g_exec, c),
                                ExecTest::program_alive(g_exec, program)};
    };
    const auto own = [&] {
        return std::vector<u32>{r.get32(w_task + TC_SIGALLOC), r.get32(w_task + TC_SIGRECVD),
                                r.get8(w_task + TC_TDNESTCNT), r.get8(w_task + TC_IDNESTCNT)};
    };
    const auto unchanged = [&](const std::vector<u32>& now, const std::vector<u32>& before) {
        for (u32 i = 0; i < now.size(); ++i) {
            if (now[i] != before[i]) {
                std::fprintf(stderr, "call %u wrote value %u\n", static_cast<u32>(late), i);
            }
            CHECK_EQ(now[i], before[i]);
        }
    };
    const auto call = [&] {
        switch (late) {
        case Late::WaitFor: (void)g_exec.wait_for(0x10000, 0); break;
        case Late::AllocSignal: (void)g_exec.alloc_signal(~0u); break;
        case Late::FreeSignal: g_exec.free_signal(16); break;
        case Late::Signal: g_exec.signal_task(m.boot, 0x20000); break;
        case Late::SignalCurrentTask: g_exec.signal_current_task(0x20000); break;
        case Late::ResetTaskState: g_exec.reset_task_state(w_task); break;
        case Late::ResetTaskSignals: g_exec.reset_task_signals(); break;
        case Late::ResetNestCounts: g_exec.reset_nest_counts(); break;
        case Late::CreatePort: (void)g_exec.create_port(); break;
        case Late::DeletePort: g_exec.delete_port(own_port); break;
        case Late::PutMsg: (void)g_exec.post_message(port, message); break;
        case Late::GetMsg: (void)g_exec.get_message(port); break;
        case Late::ReplyMsg: (void)g_exec.reply_message(answer); break;
        case Late::TimerReply: (void)g_exec.reply_timer_message(answer); break;
        case Late::BeginProgram: (void)g_exec.begin_program(child, 0x2000 >> 2, true); break;
        case Late::EndProgram: g_exec.end_program(m.boot); break;
        case Late::DetachTasks: g_exec.detach_tasks_of(m.boot); break;
        case Late::EndTasks: g_exec.end_tasks_of(m.boot); break;
        case Late::EndChildTasks: g_exec.end_child_tasks(); break;
        case Late::StopCode: g_exec.stop_code_of(child); break;
        case Late::LetRun: (void)g_exec.let_run(0); break;
        case Late::AddTask: (void)g_exec.spawn(spare, kSub, 0, false); break;
        case Late::SpawnNative:
            (void)g_exec.spawn_native(spare, run_body, &none, -1, false);
            break;
        case Late::Vector: {
            LibraryCall args;
            args.d[1] = ~0u;  // SetSignal(0, all)
            u32 d0 = 0;
            (void)g_exec.call_library(g_exec.exec_base(), exec_lvo::SetSignal, args, d0);
            break;
        }
        case Late::Count: break;
        }
    };
    // Held out here: the task's stack goes without a destructor run on it.
    std::vector<u32> shared;
    std::vector<u32> mine;
    Body w_body = [&] {
        own_port = g_exec.create_port();
        CHECK(!m.cores.go(1));  // removed meanwhile
        shared = others();
        mine = own();
        call();
        unchanged(others(), shared);
        unchanged(own(), mine);
        check::fail(__FILE__, __LINE__, "a removed task went on");
    };
    m.cores.input = true;
    w_task = start_native(r, "w", w_body);
    w = slot_of(w_task);
    CHECK(g_exec.yield_in_native());
    from_cpp(exec_lvo::RemTask, 0, w_task);
    // What its memory holds now is another's.
    r.put32(w_task + TC_SIGALLOC, 0x0001FFFF);
    r.put32(w_task + TC_SIGRECVD, 0x00010003);
    r.put8(w_task + TC_TDNESTCNT, 0x42);
    r.put8(w_task + TC_IDNESTCNT, 0x42);
    const std::vector<u32> before = others();
    const std::vector<u32> its = own();
    CHECK(m.cores.go(0));
    CHECK_EQ(m.cores.context_of(0), TaskHost::kCoreContext);
    CHECK(m.cores.was_destroyed(static_cast<u32>(w)));
    unchanged(others(), before);
    unchanged(own(), its);
}

// A task that removes itself is not one another processor removed: what its end
// calls for it is done in full.
void a_task_that_removes_itself_is_cleaned_up_in_full() {
    CoresRig m;
    Rig& r = m.r;
    struct Cleanup {
        u32 boot;
        bool done = false;
    } cleanup{m.boot};
    g_exec.set_task_end_hook(
        [](void* ctx, u32 task, bool self) {
            Cleanup& c = *static_cast<Cleanup*>(ctx);
            CHECK(self);
            const u32 port = g_exec.create_port();
            CHECK(port != 0);
            g_exec.delete_port(port);
            g_exec.signal_task(c.boot, 0x10000);
            g_exec.signal_current_task(0x20000);
            (void)g_exec.wait_for(0x10000, 0);
            g_exec.reset_task_state(task);
            LibraryCall args;
            u32 d0 = 0;
            CHECK(g_exec.call_library(g_exec.exec_base(), exec_lvo::SetSignal, args, d0));
            c.done = true;
        },
        &cleanup);
    Body w_body = [&] {
        from_cpp(exec_lvo::RemTask);
        check::fail(__FILE__, __LINE__, "a removed task went on");
    };
    start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());
    CHECK(cleanup.done);
    CHECK_EQ(r.get32(m.boot + TC_SIGRECVD), 0x30000u);
}

// What the scheduler runs on the stack of a task another processor removed,
// such as the monitor's End of a third, is done in full.
void an_end_carried_out_on_a_removed_tasks_stack_is_done_in_full() {
    CoresRig m;
    Rig& r = m.r;
    struct Ends {
        u32 boot;
        std::vector<u32> done;
    } ends{m.boot, {}};
    g_exec.set_task_end_hook(
        [](void* ctx, u32 task, bool self) {
            Ends& e = *static_cast<Ends*>(ctx);
            CHECK(!self);
            g_exec.signal_task(e.boot, 0x10000);
            e.done.push_back(task);
        },
        &ends);
    Body w_body = [&] {
        CHECK(m.cores.go(1));  // processor 1 takes the boot task
        wait_signals(r, 0x40000);
        check::fail(__FILE__, __LINE__, "a removed task went on");
    };
    m.cores.input = true;
    const u32 w_task = start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());
    CHECK(m.cores.go(0));  // w waits on processor 0
    r.code(kSub, {0x4E75});
    g_jit.flush();
    const u32 e_task = start_code(r, "e", kSub, -1);
    from_cpp(exec_lvo::RemTask, 0, w_task);
    r.put32(m.boot + TC_SIGRECVD, 0);
    g_exec.request_rescue(Rescue::End, static_cast<u32>(slot_of(e_task)), e_task);
    CHECK(m.cores.go(0));  // carried out where w halted
    CHECK((ends.done == std::vector<u32>{w_task, e_task}));
    CHECK_EQ(r.get32(m.boot + TC_SIGRECVD), 0x10000u);
    CHECK_EQ(g_exec.scheduler().find(e_task), -1);
    CHECK_EQ(m.cores.context_of(0), TaskHost::kCoreContext);
}

void stuck(int) {
    constexpr char kMessage[] = "test_exec_cores: the processors are stuck\n";
    (void)!write(STDERR_FILENO, kMessage, sizeof kMessage - 1);
    std::abort();
}

Dos g_dos;

void no_console(void*, const u8*, u32) {}

// A program that runs until it is stopped.
std::vector<u8> spinning_program() {
    std::vector<u8> file;
    // HUNK_HEADER for one hunk of one long, HUNK_CODE with BRA.S itself, and
    // HUNK_END.
    for (const u32 v : {1011u, 0u, 1u, 0u, 0u, 1u, 1001u, 1u, 0x60FE4E71u, 1010u}) {
        for (u32 shift = 32; shift != 0; shift -= 8) {
            file.push_back(static_cast<u8>(v >> (shift - 8)));
        }
    }
    return file;
}

// dos over the disk in image, which must stay, and the Process of a shell
// that no task runs yet.
u32 shell_process(Rig& r, const std::vector<u8>& image) {
    AdfVolume volume{};
    CHECK_EQ(adf_mount(image.data(), image.size(), volume), FsError::Ok);
    CHECK(g_dos.init(r.m, g_exec, volume, no_console, nullptr));
    r.cpu().a[7] = kStack;
    u32 shell = 0;
    u32 number = 0;
    CHECK(g_dos.create_shell_process(1, shell, number));
    return shell;
}

// --- Forbid and the DOS list ----------------------------------------------

// dos over the disk in image, which must stay, with no shell.
void dos_over(Rig& r, const std::vector<u8>& image) {
    AdfVolume volume{};
    CHECK_EQ(adf_mount(image.data(), image.size(), volume), FsError::Ok);
    CHECK(g_dos.init(r.m, g_exec, volume, no_console, nullptr));
}

// Calls the dos function at lvo from C++ with flags in D1: what it answers.
u32 dos_list_call(u32 lvo, u32 flags) {
    LibraryCall args;
    args.d[1] = flags;
    u32 result = 0;
    CHECK(g_exec.call_library(g_dos.dos_base(), lvo, args, result));
    return result;
}

constexpr u32 kListWrite = LDF_ALL | LDF_WRITE;
constexpr u32 kListRead = LDF_ALL | LDF_READ;

// The running task's Forbid, by the call or by the inline store.
void forbid_now(Rig& r, bool inline_forbid) {
    if (!inline_forbid) {
        CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
        return;
    }
    // ADDQ.B #1,TDNestCnt(A6) ; JMP $400.w
    r.code(kSub, {0x522E, TDNestCnt, 0x4EF8, 0x0400});
    g_jit.flush();
    r.cpu().a[6] = r.base();
    CHECK_EQ(r.go(kSub), ExitReason::Halt);
}

// A turn of a wait for another processor is not to come.
void no_wait_turn(CoresRig& m) {
    m.cores.on_relax = [] { check::fail(__FILE__, __LINE__, "a Forbid waited"); };
}

// A Forbid waits, without keeping the others out, until a task on another
// processor that holds the DOS list for writing lets go of it: the writer
// is never paused in the middle of a change.
void a_forbid_waits_for_a_task_writing_the_dos_list(bool inline_forbid) {
    CoresRig m;
    Rig& r = m.r;
    const std::vector<u8> image = build_adf("Cores", false, {});
    dos_over(r, image);
    m.cores.now_us = 1000;
    bool unlocked = false;
    bool done = false;
    Body w_body = [&] {
        CHECK(dos_list_call(dos_lvo::LockDosList, kListWrite) != 0);
        CHECK(m.cores.go(1));  // the boot task forbids on processor 1
        // Its Forbid waits for this one and keeps no one out meanwhile.
        CHECK(nobody_owns(m));
        dos_list_call(dos_lvo::UnLockDosList, kListWrite);
        unlocked = true;
        CHECK(m.cores.go(1));
        done = true;
    };
    m.cores.input = true;
    start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());  // w on processor 0, the boot task on 1
    const u32 halts = m.cores.halts[1];
    m.cores.kicks.clear();
    no_wait_turn(m);
    forbid_now(r, inline_forbid);
    CHECK_EQ(m.cores.halts[1], halts + 1);
    CHECK_EQ(m.cores.kicks_of(1), 1u);
    m.cores.on_relax = nullptr;
    CHECK(unlocked);
    CHECK(owner(m, 1));
    CHECK_EQ(read_exec_base(r, TDNestCnt, true), 0u);
    CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);
    CHECK(nobody_owns(m));
    CHECK(m.cores.go(0));
    CHECK(done);
}

// A Forbid that waits for a list's writer halts once per round: a tick ends
// one halt while the list stays the writer's, and the writer's release kicks
// the processor out of the next.
void a_forbid_halts_again_after_a_tick_until_the_writer_lets_go() {
    CoresRig m;
    Rig& r = m.r;
    const std::vector<u8> image = build_adf("Cores", false, {});
    dos_over(r, image);
    m.cores.now_us = 1000;
    bool done = false;
    Body w_body = [&] {
        CHECK(dos_list_call(dos_lvo::LockDosList, kListWrite) != 0);
        CHECK(m.cores.go(1));
        dos_list_call(dos_lvo::UnLockDosList, kListWrite);
        done = true;
        CHECK(m.cores.go(1));
    };
    m.cores.input = true;
    start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());  // w on processor 0, the boot task on 1
    const u32 halts = m.cores.halts[1];
    m.cores.kicks.clear();
    no_wait_turn(m);
    m.cores.interrupted = true;  // the first halt ends at a tick
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    CHECK_EQ(m.cores.halts[1], halts + 2);
    CHECK_EQ(m.cores.kicks_of(1), 1u);
    CHECK(done);
    m.cores.on_relax = nullptr;
    CHECK(owner(m, 1));
    CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);
    CHECK(m.cores.go(0));
}

// Readers of the DOS list, a writer that waits, and any other list's lock
// keep no Forbid back; nor does the DOS list with no gate for it.
enum class Holds { ListShared, ListWriteWaiting, OtherLock, ListWriteNoGate };

void a_forbid_goes_ahead_at_once_past(Holds holds) {
    CoresRig m;
    Rig& r = m.r;
    constexpr u32 kSem = kData + 0x600;
    constexpr u32 kSignals = 0x10000;
    const std::vector<u8> image = build_adf("Cores", false, {});
    dos_over(r, image);
    if (holds == Holds::ListWriteNoGate) {
        g_exec.remove_forbid_gate(&g_dos);
    }
    m.cores.now_us = 1000;
    r.cpu().a[0] = kSem;
    CHECK_EQ(r.exec(exec_lvo::InitSemaphore), ExitReason::Halt);
    bool permitted = false;
    bool done = false;
    u32 w_task = 0;
    Body w_body = [&] {
        if (holds == Holds::OtherLock) {
            // As a layer's or IBase's lock, which is no list's the gate
            // knows of.
            r.cpu().a[0] = kSem;
            CHECK_EQ(r.exec(exec_lvo::ObtainSemaphore), ExitReason::Halt);
        } else {
            const u32 flags = holds == Holds::ListShared ? kListRead : kListWrite;
            CHECK(dos_list_call(dos_lvo::LockDosList, flags) != 0);
        }
        if (holds == Holds::ListWriteWaiting) {
            CHECK_EQ(wait_signals(r, kSignals), ExitReason::Halt);
        } else {
            CHECK(m.cores.go(1));
        }
        // Only once the boot task's Forbid is over.
        CHECK(permitted);
        if (holds == Holds::OtherLock) {
            r.cpu().a[0] = kSem;
            CHECK_EQ(r.exec(exec_lvo::ReleaseSemaphore), ExitReason::Halt);
        } else {
            dos_list_call(dos_lvo::UnLockDosList,
                          holds == Holds::ListShared ? kListRead : kListWrite);
        }
        done = true;
        if (holds != Holds::ListWriteWaiting) {
            CHECK(m.cores.go(1));
        }
    };
    m.cores.input = true;
    w_task = start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());  // w on processor 0, the boot task on 1
    if (holds == Holds::ListWriteWaiting) {
        CHECK(m.cores.go(0));  // w waits
        CHECK_EQ(slot(slot_of(w_task)).state, TaskState::Waiting);
    }
    no_wait_turn(m);
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    CHECK(owner(m, t_core));
    if (holds == Holds::ListWriteWaiting) {
        // The Forbid's own task cannot have the list meanwhile, as on
        // AmigaOS: AttemptLockDosList answers 0.
        CHECK_EQ(dos_list_call(dos_lvo::AttemptLockDosList, kListRead), 0u);
    }
    m.cores.on_relax = nullptr;
    CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);
    permitted = true;
    if (holds == Holds::ListWriteWaiting) {
        g_exec.signal_task(w_task, kSignals);
    }
    if (t_core == 0) {
        CHECK(g_exec.yield_in_native());
    } else {
        CHECK(m.cores.go(0));
    }
    CHECK(done);
}

// A writer that keeps the DOS list for longer than the wait allows does not
// hold the Forbid up for good: it goes ahead, the log names the writer once,
// and later Forbids do not wait for that writer again while it holds on.
void a_forbid_gives_up_on_a_writer_that_holds_on() {
    CoresRig m;
    Rig& r = m.r;
    const std::vector<u8> image = build_adf("Cores", false, {});
    dos_over(r, image);
    m.cores.now_us = 1000;
    bool done = false;
    Body w_body = [&] {
        CHECK(dos_list_call(dos_lvo::LockDosList, kListWrite) != 0);
        CHECK(m.cores.go(1));
        dos_list_call(dos_lvo::UnLockDosList, kListWrite);
        done = true;
        CHECK(m.cores.go(1));
    };
    m.cores.input = true;
    start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());  // w on processor 0, the boot task on 1
    // The halts of the wait end at once and move the clock on.
    m.cores.halt_us = 100000;
    const u32 halts = m.cores.halts[1];
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    CHECK_EQ(m.cores.halts[1], halts + 5);
    CHECK(owner(m, 1));
    CHECK(m.cores.now_us >= 1000 + Exec::kForbidGateUs);
    CHECK(m.cores.now_us < 1000 + Exec::kForbidGateUs + 2 * 100000);
    CHECK(logged("exec: Forbid went ahead while w still wrote the DOS list"));
    CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);
    const u64 before = m.cores.now_us;
    no_wait_turn(m);
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    CHECK_EQ(m.cores.now_us, before);
    CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);
    m.cores.on_relax = nullptr;
    m.cores.halt_us = 0;
    CHECK(!done);
    CHECK(m.cores.go(0));
    CHECK(done);
}

// Only the time the lock is free counts towards the wait: one that comes for
// it while another task keeps it, as by a Forbid of its own, holds the
// writer up as well.
void a_forbid_counts_only_its_wait_with_the_lock_free() {
    CoresRig m;
    Rig& r = m.r;
    const std::vector<u8> image = build_adf("Cores", false, {});
    dos_over(r, image);
    m.cores.now_us = 1000;
    bool done = false;
    Body w_body = [&] {
        CHECK(dos_list_call(dos_lvo::LockDosList, kListWrite) != 0);
        CHECK(m.cores.go(1));  // the boot task forbids on processor 1
        // Processor 1 comes for the lock while this one keeps it, for longer
        // than the wait allows.
        m.cores.on_relax = [&m] { m.cores.now_us += Exec::kForbidGateUs; };
        m.cores.run(1);
        CHECK(m.cores.go(1));  // its wait goes on
        dos_list_call(dos_lvo::UnLockDosList, kListWrite);
        done = true;
        CHECK(m.cores.go(1));
    };
    m.cores.input = true;
    start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());  // w on processor 0, the boot task on 1
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    CHECK(done);
    CHECK(owner(m, 1));
    CHECK(!logged_containing("Forbid went ahead"));
    CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);
    CHECK(m.cores.go(0));
}

// A writer given up on stays so until it lets go of the list: not waited for
// again once it ran on after a Wait, nor forgotten while it waits.
void a_forbid_waits_for_a_writer_given_up_on_only_after_it_let_go() {
    CoresRig m;
    Rig& r = m.r;
    constexpr u32 kSignals = 0x10000;
    const std::vector<u8> image = build_adf("Cores", false, {});
    dos_over(r, image);
    m.cores.now_us = 1000;
    bool done = false;
    Body w_body = [&] {
        CHECK(dos_list_call(dos_lvo::LockDosList, kListWrite) != 0);
        CHECK(m.cores.go(1));  // the boot task forbids on processor 1
        CHECK_EQ(wait_signals(r, kSignals), ExitReason::Halt);
        CHECK(m.cores.go(1));  // it forbids again while this one runs
        dos_list_call(dos_lvo::UnLockDosList, kListWrite);
        done = true;
        CHECK(m.cores.go(1));
    };
    m.cores.input = true;
    const u32 w_task = start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());  // w on processor 0, the boot task on 1
    m.cores.halt_us = 100000;
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    CHECK(logged("exec: Forbid went ahead while w still wrote the DOS list"));
    CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);
    m.cores.halt_us = 0;
    CHECK(m.cores.go(0));  // w waits, the list still its
    CHECK_EQ(slot(slot_of(w_task)).state, TaskState::Waiting);
    no_wait_turn(m);
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);
    g_exec.signal_task(w_task, kSignals);
    m.cores.on_relax = nullptr;
    CHECK(m.cores.go(0));  // w runs on with the list
    CHECK_EQ(slot(slot_of(w_task)).state, TaskState::Running);
    no_wait_turn(m);
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    CHECK(owner(m, 1));
    CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);
    m.cores.on_relax = nullptr;
    CHECK(!done);
    CHECK(m.cores.go(0));
    CHECK(done);
}

// The other way round: under a task's Forbid no other task gets the DOS
// list, not even by AttemptLockDosList, until the Permit; and a task that
// writes the DOS list keeps no one from another list's lock.
void the_dos_list_waits_for_a_forbid_and_for_no_other_lock(bool attempt) {
    CoresRig m;
    Rig& r = m.r;
    constexpr u32 kSem = kData + 0x600;
    const std::vector<u8> image = build_adf("Cores", false, {});
    dos_over(r, image);
    m.cores.now_us = 1000;
    r.cpu().a[0] = kSem;
    CHECK_EQ(r.exec(exec_lvo::InitSemaphore), ExitReason::Halt);
    bool permitted = false;
    bool locked = false;
    Body w_body = [&] {
        CHECK(m.cores.go(1));  // the boot task forbids on processor 1
        const u32 head = dos_list_call(
            attempt ? dos_lvo::AttemptLockDosList : dos_lvo::LockDosList, kListWrite);
        CHECK(head != 0);
        CHECK(permitted);
        locked = true;
        CHECK(m.cores.go(1));
        dos_list_call(dos_lvo::UnLockDosList, kListWrite);
        CHECK(m.cores.go(1));
    };
    m.cores.input = true;
    start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());  // w on processor 0, the boot task on 1
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    CHECK(owner(m, 1));
    CHECK(m.cores.go(0));  // w comes for the lock, in vain
    CHECK(!locked);
    CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);
    permitted = true;
    CHECK(m.cores.go(0));
    CHECK(locked);
    // w writes the list now; another lock is the boot task's at once.
    no_wait_turn(m);
    r.cpu().a[0] = kSem;
    CHECK_EQ(r.exec(exec_lvo::ObtainSemaphore), ExitReason::Halt);
    CHECK_EQ(r.get32(kSem + SS_OWNER), find_task(r));
    r.cpu().a[0] = kSem;
    CHECK_EQ(r.exec(exec_lvo::ReleaseSemaphore), ExitReason::Halt);
    m.cores.on_relax = nullptr;
    CHECK(m.cores.go(0));
}

// A Forbid in code a native runs in a closed run, as a hook or a BOOPSI
// dispatcher, takes effect at once while another task writes the DOS list:
// the native holds the lock all through, and the wait would let it go in
// its middle.
void a_forbid_in_a_closed_run_keeps_the_lock(bool inline_forbid) {
    CoresRig m;
    Rig& r = m.r;
    const std::vector<u8> image = build_adf("Cores", false, {});
    dos_over(r, image);
    m.cores.now_us = 1000;
    bool done = false;
    Body w_body = [&] {
        CHECK(dos_list_call(dos_lvo::LockDosList, kListWrite) != 0);
        CHECK(m.cores.go(1));  // the boot task forbids on processor 1
        dos_list_call(dos_lvo::UnLockDosList, kListWrite);
        done = true;
        CHECK(m.cores.go(1));
    };
    m.cores.input = true;
    start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());  // w on processor 0, the boot task on 1
    struct Probe {
        CoresRig* m;
        bool owned;
    } probe{&m, false};
    const u16 id = g_jit.add_native(
        [](void* ctx, Machine&) {
            Probe& p = *static_cast<Probe*>(ctx);
            p.owned = owner(*p.m, 1);
        },
        &probe, "probe");
    const u16 call = static_cast<u16>(0xA000 | id);
    if (inline_forbid) {
        // ADDQ.B #1,TDNestCnt(A6) ; probe ; SUBQ.B #1,TDNestCnt(A6) ; RTS
        r.code(kSub + 0x100, {0x522E, TDNestCnt, call, 0x532E, TDNestCnt, 0x4E75});
    } else {
        // JSR Forbid(A6) ; probe ; JSR Permit(A6) ; RTS
        r.code(kSub + 0x100, {0x4EAE, disp(exec_lvo::Forbid), call, 0x4EAE,
                              disp(exec_lvo::Permit), 0x4E75});
    }
    const u16 hook = g_jit.add_native(
        [](void*, Machine&) { CHECK(g_jit.call_guest(kSub + 0x100, 100) == ExitReason::Returned); },
        nullptr, "hook");
    r.code(kSub + 0x80, {static_cast<u16>(0xA000 | hook), 0x4EF8, 0x0400});
    g_jit.flush();
    no_wait_turn(m);
    r.cpu().a[6] = r.base();
    CHECK_EQ(r.go(kSub + 0x80), ExitReason::Halt);
    m.cores.on_relax = nullptr;
    CHECK(probe.owned);
    CHECK(nobody_owns(m));
    CHECK(!done);
    CHECK(m.cores.go(0));
    CHECK(done);
}

// --- commands run by a native ---------------------------------------------

constexpr u32 kSegment = kData + 0x1000;  // a loaded command's one segment
constexpr u32 kCommand = kSegment + 4;    // where its code is
constexpr u32 kCaller = kSub + 0x400;     // the code that runs it
constexpr u32 kCounted = kData + 0x800;

// Writes at caller code that calls RunCommand and ends.
void write_caller(Rig& r, u32 caller) {
    // JSR -RunCommand(A6) ; JMP $400.w
    r.code(caller, {0x4EAE, disp(dos_lvo::RunCommand), 0x4EF8, 0x0400});
    g_jit.flush();
}

// The running task runs the segment through that code: how its run ended.
ExitReason run_segment(Rig& r, u32 segment = kSegment, u32 caller = kCaller) {
    r.cpu().a[6] = g_dos.dos_base();
    r.cpu().d[1] = segment >> 2;
    r.cpu().d[2] = 4096;
    r.cpu().d[3] = kData + 0x700;  // no argument bytes
    r.cpu().d[4] = 0;
    return r.go(caller, ~0ull);
}

// The A-line of a native that does what hook holds.
u16 add_hook(std::function<void()>& hook) {
    const u16 id = g_jit.add_native(
        [](void* ctx, Machine&) { (*static_cast<std::function<void()>*>(ctx))(); }, &hook,
        "hook");
    return static_cast<u16>(0xA000 | id);
}

// A shell whose task runs the command at kSegment by RunCommand once the boot
// task lets it. The command first does what at_start holds, then counts to
// last.
template <typename Cores>
struct ShellCommand {
    explicit ShellCommand(u32 last) {
        m.cores.input = true;
        shell = shell_process(m.r, image);
        m.r.code(kCommand, {add_hook(at_start)});
        count_to(m.r, kCommand + 2, kCounted, last);
        write_caller(m.r, kCaller);
    }

    // Starts the shell; back once the boot task goes on.
    void start() {
        CHECK_EQ(g_exec.spawn_native(shell, run_body, &body, 0, true), shell);
        CHECK(g_exec.yield_in_native());
    }

    u32 counted() const { return m.r.get32(kCounted); }

    RigOn<Cores> m;
    const std::vector<u8> image = build_adf("Cores", false, {});
    std::function<void()> at_start;
    u32 shell = 0;
    ExitReason ended = ExitReason::None;
    u32 result = 0;  // D0 as the shell's code left it
    Body body = [this] {
        ended = run_segment(m.r);
        result = m.r.cpu().d[0];
    };
};

// Ends the slice of the processor the caller is on, as its tick does.
void end_slice(Processors& cores) {
    cores.slice_ended[t_core] = true;
    g_jit.request_resched(t_core);
}

// Lets processor 1 in once this one is in the new code that follows.
void let_processor_1_in(Processors& cores) {
    cores.on_serialize = [&cores] { cores.run(1); };
}

// A command RunCommand runs is preempted at its slice's end, as the caller's
// code is: here for a task of equal priority.
template <typename Cores>
void a_command_run_by_a_native_is_preempted() {
    ShellCommand<Cores> c(1000);
    c.at_start = [&] { end_slice(c.m.cores); };
    c.start();
    CHECK_EQ(c.counted(), 0u);
    CHECK_EQ(ExecTest::run_depth(g_exec, slot_of(c.shell)), 2u);
    CHECK(g_exec.yield_in_native());  // it goes on to its end
    CHECK_EQ(c.counted(), 1000u);
    CHECK_EQ(c.ended, ExitReason::Halt);
    CHECK_EQ(g_exec.scheduler().find(c.shell), -1);
}

// While such a command computes its processor holds no lock, and another comes
// into the system.
void another_processor_comes_in_while_a_command_computes() {
    ShellCommand<Processors> c(1000);
    c.at_start = [&] { let_processor_1_in(c.m.cores); };
    c.start();  // the boot task goes on on processor 1
    CHECK_EQ(c.m.cores.context_of(1), 0u);
    CHECK(g_jit.in_translated_code(0));
    CHECK(c.m.cores.lock.held_by(1));
    CHECK_EQ(c.counted(), 0u);
    CHECK(c.m.cores.go(0));
    CHECK_EQ(c.counted(), 1000u);
    CHECK_EQ(c.ended, ExitReason::Halt);
}

// A Forbid held over the call keeps the others out while the command runs, and
// its slice's end switches to no task.
void a_forbid_over_a_command_keeps_the_others_out() {
    ShellCommand<Processors> c(1000);
    bool kept_out = false;
    c.at_start = [&] {
        end_slice(c.m.cores);
        c.m.cores.on_serialize = [&] {
            c.m.cores.run(1);
            kept_out = owner(c.m, 0) && c.m.cores.parked[1];
        };
    };
    c.body = [&] {
        from_cpp(exec_lvo::Forbid);
        c.ended = run_segment(c.m.r);
        from_cpp(exec_lvo::Permit);
    };
    c.start();  // back once the shell is done
    CHECK(kept_out);
    CHECK_EQ(c.counted(), 1000u);
    CHECK_EQ(c.ended, ExitReason::Halt);
}

// The monitor's End of the shell ends a command preempted inside RunCommand,
// and the run that called for it.
template <typename Cores>
void an_end_reaches_a_preempted_command() {
    ShellCommand<Cores> c(100000);
    c.at_start = [&] { end_slice(c.m.cores); };
    c.start();
    g_exec.request_rescue(Rescue::End, static_cast<u32>(slot_of(c.shell)), c.shell);
    g_exec.run_rescue();
    CHECK(g_exec.yield_in_native());
    CHECK_EQ(c.ended, ExitReason::Stopped);
    CHECK_EQ(c.counted(), 0u);
    CHECK_EQ(g_exec.scheduler().find(c.shell), -1);
}

// So it does one that computes on another processor.
void an_end_reaches_a_command_computing_elsewhere() {
    ShellCommand<Processors> c(100000);
    c.at_start = [&] { let_processor_1_in(c.m.cores); };
    c.start();
    CHECK(g_jit.in_translated_code(0));
    g_exec.request_rescue(Rescue::End, static_cast<u32>(slot_of(c.shell)), c.shell);
    g_exec.run_rescue();
    CHECK(c.m.cores.go(0));
    CHECK_EQ(c.ended, ExitReason::Stopped);
    CHECK(c.counted() < 100000u);
    CHECK_EQ(g_exec.scheduler().find(c.shell), -1);
}

// An End as the system monitor asks for it: queued by its interrupt, and
// taken by the processor that next holds the lock and looks.
struct QueuedEnd {
    u32 slot = 0;
    u32 task = 0;
    bool queued = false;

    static void take(void* ctx) {
        QueuedEnd& end = *static_cast<QueuedEnd*>(ctx);
        if (std::exchange(end.queued, false)) {
            g_exec.request_rescue(Rescue::End, end.slot, end.task);
        }
    }
};

// The monitor's interrupt comes while a command under Forbid computes in a run
// that keeps the lock. On the processor that holds it the monitor is let in,
// on another it stays out; either way it is told of the shell and of the
// processor that runs it, and its End reaches the command at the next block.
void an_end_reaches_a_command_that_keeps_the_lock(u32 monitor_core) {
    ShellCommand<Processors> c(100000);
    QueuedEnd end;
    LockEntry entry = LockEntry::Taken;
    bool listed = false;
    c.at_start = [&] {
        c.m.cores.on_serialize = [&] {
            CHECK(c.m.cores.lock.held_by(0));
            CHECK(!g_jit.in_translated_code(0));
            entry = c.m.cores.lock.enter_from_interrupt(monitor_core);
            const u32 s = static_cast<u32>(slot_of(c.shell));
            TaskInfo info;
            listed = g_exec.task_info(s, info) && info.task_addr == c.shell &&
                     info.state == TaskState::Running && info.core == 0 && info.forbid;
            end = {s, c.shell, true};
            g_jit.raise_attention();
        };
    };
    c.body = [&] {
        from_cpp(exec_lvo::Forbid);
        c.ended = run_segment(c.m.r);
    };
    g_exec.set_rescue_source(&QueuedEnd::take, &end);
    c.start();  // back once the shell is gone
    g_exec.set_rescue_source(nullptr, nullptr);
    CHECK_EQ(entry, monitor_core == 0 ? LockEntry::Held : LockEntry::Busy);
    CHECK(listed);
    CHECK_EQ(c.ended, ExitReason::Stopped);
    CHECK(c.counted() < 100000u);
    CHECK_EQ(g_exec.scheduler().find(c.shell), -1);
    CHECK(c.m.cores.lock.held_by(0));
    CHECK(nobody_owns(c.m));
    CHECK(lets_in(c.m, 1));
}

// The poll at a slice's end brings Ctrl+C to a command RunCommand runs.
template <typename Cores>
void ctrl_c_reaches_a_command_run_by_a_native() {
    ShellCommand<Cores> c(1);
    // The command looks for Ctrl+C instead: 1 once it has it, 2 after 1000
    // looks without.
    c.m.r.code(kCommand + 2,
               {0x2C78, 0x0004,                              // MOVEA.L 4.W,A6
                0x263C, 0x0000, 1000,                        // MOVE.L #1000,D3
                0x7000, 0x223C, 0x0000, SIGBREAKF_CTRL_C,    // the look: D0 0, D1 Ctrl+C
                0x4EAE, disp(exec_lvo::SetSignal),           // JSR -SetSignal(A6)
                0x0800, 12, 0x6608,                          // BTST #12,D0 ; BNE.S got
                0x5383, 0x66EA,                              // SUBQ.L #1,D3 ; BNE.S look
                0x7002, 0x4E75, 0x7001, 0x4E75});            // 2 ; got: 1
    g_jit.flush();
    c.at_start = [&] {
        c.m.cores.on_poll = [&] { g_exec.signal_task(c.shell, SIGBREAKF_CTRL_C); };
        end_slice(c.m.cores);
    };
    c.start();
    CHECK(g_exec.yield_in_native());
    CHECK_EQ(c.result, 1u);
    CHECK_EQ(c.ended, ExitReason::Halt);
}

// Commands that shells run by RunCommand are preempted on every processor and
// go on on whichever takes them.
void commands_run_by_natives_move_between_processors() {
    RigOn<ThreadProcessors> m(4);
    Rig& r = m.r;
    constexpr u32 kShells = 5;
    constexpr u32 kRounds = 20;
    constexpr u32 kLast = 20000;
    const std::vector<u8> image = build_adf("Cores", false, {});
    u32 shells[kShells];
    shells[0] = shell_process(r, image);
    for (u32 i = 1; i < kShells; ++i) {
        u32 number = 0;
        CHECK(g_dos.create_shell_process(1, shells[i], number));
    }
    const u32 code = g_exec.raw_alloc(4096, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(code != 0);
    const u32 spin = code;
    r.code(spin, {0x343C, 500, 0x51CA, 0xFFFE, 0x4EF8, 0x0400});  // MOVE.W #500,D2 ; DBRA
    u32 done = 0;
    Body bodies[kShells];
    for (u32 i = 0; i < kShells; ++i) {
        const u32 segment = code + 0x100 + i * 0x40;
        const u32 caller = code + 0x400 + i * 0x10;
        const u32 counter = code + 0x600 + i * 4;
        count_to(r, segment + 4, counter, kLast);
        write_caller(r, caller);
        bodies[i] = [&r, &done, segment, caller, counter] {
            for (u32 round = 0; round < kRounds; ++round) {
                r.put32(counter, 0);
                HOST_CHECK(run_segment(r, segment, caller) == ExitReason::Halt);
                HOST_CHECK(r.get32(counter) == kLast);
            }
            ++done;  // under the lock, as the native task's own code is
        };
    }

    bool preempted_inside = false;
    std::function<void()> scenario = [&] {
        for (u32 i = 0; i < kShells; ++i) {
            CHECK_EQ(g_exec.spawn_native(shells[i], run_body, &bodies[i], 0, true), shells[i]);
        }
        while (g_exec.scheduler().active_count() > 1) {
            CHECK_EQ(r.go(spin), ExitReason::Halt);
            for (const u32 shell : shells) {
                const i32 s = slot_of(shell);
                preempted_inside = preempted_inside ||
                                   (s >= 0 && slot(s).state == TaskState::Ready &&
                                    ExecTest::run_depth(g_exec, s) == 2);
            }
        }
        m.cores.finish();
    };

    std::signal(SIGALRM, stuck);
    alarm(120);
    m.cores.run_threads(scenario);
    alarm(0);

    CHECK_EQ(done, kShells);
    CHECK(preempted_inside);
    CHECK(m.cores.moves() > 0);
}

// How a shell comes to the command it is removed in.
enum class RunBy { RunCommandIn, RunCommandFromCpp, RunCommandFromCode };

// A shell process another processor removed while a command ran in it leaves
// dos as soon as the command's run is over: the process is cleaned up, the
// stack dos gave the command with it, and its memory and context may be
// another's.
void a_removed_shell_leaves_dos_after_its_command(RunBy by) {
    CoresRig m;
    Rig& r = m.r;
    const std::vector<u8> image = build_adf("Cores", false, {{"C/Spin", spinning_program()}});
    const u32 shell = shell_process(r, image);
    // A command run in the shell gets a stack of its own, as RunCommand's.
    r.put32((r.get32(shell + pr_CLI) << 2) + cli_DefaultStack, 8192 / 4);
    u32 number = 0;
    std::function<void()> let_in = [&] { let_processor_1_in(m.cores); };
    if (by == RunBy::RunCommandFromCode) {
        r.code(kCommand, {add_hook(let_in)});
        count_to(r, kCommand + 2, kCounted, 1000000);
        write_caller(r, kCaller);
    }
    // What the run's end would write, in a process and its CLI: filled in for
    // the process that has taken the removed one's context.
    std::vector<u32> written;
    const auto untouched = [&] {
        CHECK(!written.empty());
        for (u32 i = 0; i < written.size(); ++i) {
            CHECK_EQ(r.get32(written[i]), 0x5A5A0000u + i);
        }
    };
    Body s_body = [&] {
        CHECK(m.cores.go(1));  // processor 1 takes the boot task
        const u32 args = r.str(kData + 0x700, "");
        if (by == RunBy::RunCommandFromCode) {
            (void)run_segment(r);
        } else if (by == RunBy::RunCommandFromCpp) {
            const u32 seglist = g_dos.load_seg("C:Spin");
            CHECK(seglist != 0);
            let_processor_1_in(m.cores);
            LibraryCall call;
            call.d[1] = seglist;
            call.d[2] = 4096;
            call.d[3] = args;
            u32 d0 = 0;
            (void)g_exec.call_library(g_dos.dos_base(), dos_lvo::RunCommand, call, d0);
        } else {
            let_processor_1_in(m.cores);
            u32 result = 0;
            (void)g_dos.run_command_in(shell, "C:Spin", "", result, ~0ull);
        }
        untouched();
        check::fail(__FILE__, __LINE__, "a removed task went on");
    };
    m.cores.input = true;
    CHECK_EQ(g_exec.spawn_native(shell, run_body, &s_body, 0, true), shell);
    const i32 s = slot_of(shell);
    CHECK(g_exec.yield_in_native());
    CHECK(m.cores.go(0));  // its command runs on processor 0
    CHECK(g_jit.in_translated_code(0));
    const u32 home = r.get32(shell + pr_HomeDir);
    const u32 command_stack = r.get32(shell + TC_SPLOWER);
    const u32 command_stack_bytes = r.get32(shell + pr_StackSize);
    CHECK_EQ(command_stack_bytes, by == RunBy::RunCommandIn ? 8192u : 4096u);
    from_cpp(exec_lvo::RemTask, 0, shell);
    // The command's stack went with the process.
    CHECK_EQ(g_exec.alloc_abs(command_stack_bytes, command_stack), command_stack);
    g_exec.free_mem(command_stack, command_stack_bytes);
    // The command's PROGDIR: lock went with the process.
    if (by == RunBy::RunCommandIn) {
        CHECK(home != 0);
        LibraryCall dup;
        dup.d[1] = home;
        u32 copy = 1;
        CHECK(g_exec.call_library(g_dos.dos_base(), dos_lvo::DupLock, dup, copy));
        CHECK_EQ(copy, 0u);
    }
    u32 next = 0;
    CHECK(g_dos.create_shell_process(2, next, number));
    const u32 cli = r.get32(next + pr_CLI) << 2;
    written = {next + TC_SIGALLOC,   next + TC_SIGRECVD,  next + TC_SPLOWER,
               next + TC_SPUPPER,    next + TC_SPREG,     next + pr_Arguments,
               next + pr_CIS,        next + pr_COS,       next + pr_HomeDir,
               next + pr_StackSize,  next + pr_ReturnAddr, cli + cli_Module,
               cli + cli_ReturnCode};
    for (u32 i = 0; i < written.size(); ++i) {
        r.put32(written[i], 0x5A5A0000u + i);
    }
    const u32 free_before = g_exec.free_bytes();
    CHECK(m.cores.go(0));
    untouched();
    CHECK_EQ(m.cores.context_of(0), TaskHost::kCoreContext);
    CHECK(m.cores.was_destroyed(static_cast<u32>(s)));
    // Nothing is given back after the removal.
    CHECK_EQ(g_exec.free_bytes(), free_before);
    CHECK(!logged_containing("C:Spin ended with"));
}

// --- polls on stacks of tasks that do not run ----------------------------

// Where a processor stands when its poll or timer expiry runs.
enum class Stands { Waiting, Suspended, Own };

// What a probe saw: whether its processor kept the others out, and whether
// processor 0 ran translated code.
struct Seen {
    CoresRig* m;
    std::vector<std::pair<bool, bool>> at;
};

u16 add_probe(Seen& seen) {
    const u16 id = g_jit.add_native(
        [](void* ctx, Machine&) {
            Seen& s = *static_cast<Seen*>(ctx);
            s.at.emplace_back(owner(*s.m, t_core), g_jit.in_translated_code(0));
        },
        &seen, "probe");
    return static_cast<u16>(0xA000 | id);
}

// Code of a poll or a timer expiry that forbids and disables, by the calls or
// inline, keeps the other processors out until it has permitted and enabled
// again, on whatever stack it runs: a task's that waits or is suspended, or a
// processor's own. A task that waits under a Forbid of its own keeps no one
// out.
void a_polls_forbid_keeps_the_other_processors_out(Stands on, bool inline_forbid, bool expiry,
                                                   bool task_forbids = false) {
    CoresRig m;
    Rig& r = m.r;
    constexpr u32 kCounter = kData + 0x800;
    constexpr u32 kPoll = kSub + 0x200;
    Seen seen{&m, {}};
    const u16 probe = add_probe(seen);
    if (inline_forbid) {
        // MOVEA.L 4.W,A6, then ADDQ.B and SUBQ.B #1 on the nest counts
        r.code(kPoll, {0x2C78, 0x0004, 0x522E, TDNestCnt, probe, 0x522E, IDNestCnt, 0x532E,
                       TDNestCnt, probe, 0x532E, IDNestCnt, probe, 0x4E75});
    } else {
        // MOVEA.L 4.W,A6, then Forbid, Disable, Permit and Enable
        r.code(kPoll, {0x2C78, 0x0004, 0x4EAE, disp(exec_lvo::Forbid), probe, 0x4EAE,
                       disp(exec_lvo::Disable), 0x4EAE, disp(exec_lvo::Permit), probe, 0x4EAE,
                       disp(exec_lvo::Enable), probe, 0x4E75});
    }
    count_to(r, kSub, kCounter, 100);
    r.code(kSub + 0x100, {0x4EF8, 0x0400});  // JMP $400.w
    // JSR -Wait(A6) ; JMP $400.w, run with no flush once p is under way.
    r.code(kSub + 0x140, {0x4EAE, disp(exec_lvo::Wait), 0x4EF8, 0x0400});
    g_jit.flush();

    bool ran = false;
    std::function<void()> guest = [&] {
        ran = true;
        CHECK(nobody_owns(m));
        CHECK(task_forbids || g_jit.in_translated_code(0));
        CHECK_EQ(g_jit.call_guest(kPoll, 100), ExitReason::Returned);
        CHECK(nobody_owns(m));
        if (on == Stands::Waiting) {
            g_exec.signal_task(m.boot, 0x10000);
        } else if (on == Stands::Suspended) {
            g_exec.request_rescue(Rescue::Resume, 0, m.boot);
        }
    };
    // A timer expiry that runs the code is armed by a poll, so that it comes
    // where the poll stood.
    struct Timer {
        bool due = false;
        std::function<void()>* code = nullptr;
    } timer{false, &guest};
    if (expiry) {
        CHECK(g_exec.add_timer_hook(TimerHook{
            [](void* ctx, u64) {
                Timer& t = *static_cast<Timer*>(ctx);
                if (std::exchange(t.due, false)) {
                    (*t.code)();
                }
            },
            nullptr, &timer}));
    }
    const auto arm = [&] {
        m.cores.on_poll = [&] {
            if (expiry) {
                timer.due = true;
                // The halt before the expiry ends, by a kick: another processor
                // than the first halts on through a mere interrupt.
                m.cores.before_halt = [&] {
                    ExecTest::kick(g_exec, t_core);
                    m.cores.interrupted = true;
                };
            } else {
                guest();
            }
        };
    };
    m.cores.input = true;
    if (on == Stands::Own) {
        // Processor 1 starts while the boot task runs a block on processor 0,
        // and has no task to take.
        arm();
        m.cores.on_serialize = [&] { m.cores.run(1); };
        CHECK_EQ(r.go(kSub + 0x100), ExitReason::Halt);
    } else {
        const u32 p_task = start_code(r, "p", kSub);
        m.cores.on_serialize = [&] { m.cores.run(1); };
        CHECK(g_exec.yield_in_native());  // p counts on processor 0
        CHECK(g_exec.scheduler().find(p_task) >= 0);
        if (task_forbids) {
            from_cpp(exec_lvo::Forbid);
        }
        arm();
        if (on == Stands::Waiting) {
            r.cpu().a[6] = r.base();
            r.cpu().d[0] = 0x10000;
            CHECK_EQ(r.go(kSub + 0x140), ExitReason::Halt);
        } else {
            g_exec.request_rescue(Rescue::Suspend, 0, m.boot);
            CHECK_EQ(r.go(kSub + 0x100), ExitReason::Halt);
        }
        CHECK(!slot(0).suspended);
        if (task_forbids) {
            CHECK(owner(m, 1));
            from_cpp(exec_lvo::Permit);
        }
        CHECK(m.cores.go(0));  // p goes on to its end
        CHECK_EQ(r.get32(kCounter), 100u);
    }
    CHECK(ran);
    CHECK((seen.at == std::vector<std::pair<bool, bool>>{{true, false}, {true, false},
                                                          {false, false}}));
    CHECK(nobody_owns(m));
}

// A Forbid that a poll's code leaves behind keeps no one out once the poll is
// over.
void a_forbid_a_poll_leaves_ends_with_it() {
    CoresRig m;
    Rig& r = m.r;
    constexpr u32 kPoll = kSub + 0x200;
    Seen seen{&m, {}};
    const u16 probe = add_probe(seen);
    // MOVEA.L 4.W,A6 ; JSR -Forbid(A6) ; probe ; RTS
    r.code(kPoll, {0x2C78, 0x0004, 0x4EAE, disp(exec_lvo::Forbid), probe, 0x4E75});
    r.code(kSub + 0x100, {0x4EF8, 0x0400});  // JMP $400.w
    g_jit.flush();
    bool looked = false;
    m.cores.input = true;
    m.cores.on_poll = [&] {
        CHECK_EQ(g_jit.call_guest(kPoll, 100), ExitReason::Returned);
        m.cores.before_halt = [&] {
            CHECK(nobody_owns(m));
            looked = true;
        };
    };
    m.cores.on_serialize = [&] { m.cores.run(1); };
    CHECK_EQ(r.go(kSub + 0x100), ExitReason::Halt);
    CHECK((seen.at == std::vector<std::pair<bool, bool>>{{true, false}}));
    CHECK(looked);
}

// A poll's code that waits under its Forbid lets the other processors in while
// it does, and keeps them out again as it goes on.
void a_poll_that_waits_under_its_forbid_lets_the_others_in() {
    CoresRig m;
    Rig& r = m.r;
    constexpr u32 kPoll = kSub + 0x200;
    Seen seen{&m, {}};
    const u16 probe = add_probe(seen);
    // MOVEA.L 4.W,A6 ; Forbid ; probe ; MOVE.L #Ctrl+C,D0 ; Wait ; probe ;
    // Permit ; probe ; RTS
    r.code(kPoll, {0x2C78, 0x0004, 0x4EAE, disp(exec_lvo::Forbid), probe, 0x203C, 0x0000,
                   static_cast<u16>(SIGBREAKF_CTRL_C), 0x4EAE, disp(exec_lvo::Wait), probe,
                   0x4EAE, disp(exec_lvo::Permit), probe, 0x4E75});
    r.code(kSub + 0x100, {0x4EF8, 0x0400});  // JMP $400.w
    g_jit.flush();
    // A timer is pending, so the end of a slice polls.
    CHECK(g_exec.add_timer_hook(
        TimerHook{nullptr, [](void*) { return true; }, nullptr}));
    bool looked = false;
    m.cores.input = true;
    m.cores.slice_ended[0] = true;
    m.cores.on_poll = [&] {
        m.cores.before_halt = [&] {
            CHECK(nobody_owns(m));
            looked = true;
            t_core = 1;
            (void)ExecTest::acquire(g_exec);  // a processor without a task
            g_exec.signal_task(m.boot, SIGBREAKF_CTRL_C);
            ExecTest::release(g_exec);
            t_core = 0;
        };
        CHECK_EQ(g_jit.call_guest(kPoll, 100), ExitReason::Returned);
    };
    CHECK_EQ(r.go(kSub + 0x100), ExitReason::Halt);
    CHECK(looked);
    CHECK_EQ(seen.at.size(), 3u);
    CHECK(seen.at[0].first && seen.at[1].first && !seen.at[2].first);
    CHECK(nobody_owns(m));
}

// --- one processor alone --------------------------------------------------

// As the monitor asks, for any of its requests that name no task.
void ask(Rescue op) {
    g_exec.request_rescue(op, 0, 0);
    g_exec.run_rescue();
}

// A block of 68000 code, before which the running task is preempted if due.
void run_a_block(Rig& r) {
    r.code(kSub, {0x4EF8, 0x0400});
    g_jit.flush();
    CHECK_EQ(r.go(kSub), ExitReason::Halt);
}

// Whether the processor stands on its own stack, with no task.
bool on_own_stack(const CoresRig& m, u32 core) {
    return m.cores.context_of(core) == TaskHost::kCoreContext + core;
}

// Told to run tasks on the first processor alone, another leaves its task for
// that one at its next block, and takes tasks again once told so.
void one_core_moves_the_tasks_to_the_first_processor() {
    CoresRig m;
    Rig& r = m.r;
    bool taken_again = false;
    Body w_body = [&] {
        CHECK(m.cores.go(1));  // processor 1 takes the boot task
        // Back once the boot task left processor 1, to be taken here.
        CHECK(on_own_stack(m, 1));
        CHECK_EQ(slot(0).state, TaskState::Ready);
        CHECK_EQ(slot(0).core, -1);
        CHECK_EQ(slot(0).stack_core, -1);
        CHECK(on_list(r, TaskReady, m.boot));
        CHECK(g_exec.yield_in_native());
        CHECK_EQ(t_core, 1u);
        taken_again = true;
        CHECK(m.cores.go(0));
    };
    start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());
    // The boot task, on processor 1.
    CHECK_EQ(t_core, 1u);
    CHECK_EQ(g_exec.cores(), 2u);
    CHECK(!g_exec.one_core());
    ask(Rescue::OneCore);
    CHECK(g_exec.one_core());
    CHECK(logged("exec: tasks run on core 0 only"));
    run_a_block(r);
    CHECK_EQ(t_core, 0u);
    CHECK_EQ(m.cores.context_of(0), 0u);
    CHECK_EQ(slot(0).core, 0);
    CHECK_EQ(r.get8(m.boot + TC_STATE), TS_RUN);
    CHECK(!on_list(r, TaskReady, m.boot));
    CHECK_EQ(find_task(r), m.boot);
    // Nothing there for it, whatever wakes it.
    CHECK(m.cores.go(1));
    CHECK(on_own_stack(m, 1));
    m.cores.kicks.clear();
    ask(Rescue::AllCores);
    CHECK(!g_exec.one_core());
    CHECK(logged("exec: tasks run on all cores"));
    CHECK(m.cores.kicks_of(1) >= 1);
    CHECK(m.cores.go(1));  // processor 1 takes w, which the boot task left
    CHECK(taken_again);
}

// With tasks on the first processor alone, where no Forbid can wait for a
// writer of the DOS list, the writer is not preempted by a task of its own
// priority at the end of its time slice until it lets go of the list.
void with_one_core_a_dos_list_writer_keeps_its_processor() {
    CoresRig m;
    Rig& r = m.r;
    const std::vector<u8> image = build_adf("Cores", false, {});
    dos_over(r, image);
    ask(Rescue::OneCore);
    bool ran = false;
    Body w_body = [&] { ran = true; };
    start_native(r, "w", w_body);
    CHECK(dos_list_call(dos_lvo::LockDosList, kListWrite) != 0);
    m.cores.slice_ended[0] = true;
    run_a_block(r);
    CHECK(!ran);
    // A reader is preempted as ever.
    dos_list_call(dos_lvo::UnLockDosList, kListWrite);
    CHECK(dos_list_call(dos_lvo::LockDosList, kListRead) != 0);
    m.cores.slice_ended[0] = true;
    run_a_block(r);
    CHECK(ran);
    dos_list_call(dos_lvo::UnLockDosList, kListRead);
    ask(Rescue::AllCores);
}

// The running task's Forbid, by the call or by the inline store at code,
// which leaves kSub to another task's block.
void forbid_from(Rig& r, u32 code, bool inline_forbid) {
    if (!inline_forbid) {
        CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
        return;
    }
    // ADDQ.B #1,TDNestCnt(A6) ; JMP $400.w
    r.code(code, {0x522E, TDNestCnt, 0x4EF8, 0x0400});
    g_jit.flush();
    r.cpu().a[6] = r.base();
    CHECK_EQ(r.go(code), ExitReason::Halt);
}

// With tasks on the first processor alone, a task of higher priority still
// preempts a writer of the DOS list, which then waits behind the tasks of
// its own priority. The Forbid of the one that runs first hands it the
// processor, which it keeps from every task until it lets go; only then
// does the Forbid take effect.
void with_one_core_a_forbid_hands_the_processor_to_a_preempted_writer(bool inline_forbid) {
    CoresRig m;
    Rig& r = m.r;
    constexpr u32 kSignals = 0x10000;
    const std::vector<u8> image = build_adf("Cores", false, {});
    dos_over(r, image);
    m.cores.now_us = 1000;
    ask(Rescue::OneCore);
    bool unlocked = false;
    bool forbade = false;
    bool h_again = false;
    Body h_body = [&] {
        CHECK_EQ(wait_signals(r, kSignals), ExitReason::Halt);
        CHECK_EQ(wait_signals(r, kSignals), ExitReason::Halt);
        h_again = true;
        CHECK_EQ(wait_signals(r, kSignals), ExitReason::Halt);
    };
    Body c_body = [&] {
        forbid_from(r, kSub + 0x40, inline_forbid);
        CHECK(unlocked);
        forbade = true;
        CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);
    };
    const u32 h = start_native(r, "h", h_body, 1);
    CHECK(g_exec.yield_in_native());  // h waits
    start_native(r, "c", c_body);
    CHECK(dos_list_call(dos_lvo::LockDosList, kListWrite) != 0);
    g_exec.signal_task(h, kSignals);
    // h preempts the boot task and waits again; c runs first and forbids.
    run_a_block(r);
    CHECK(!forbade);
    CHECK(!owner(m, 0));
    // Back with the list, as c's Forbid waits: h, woken, comes no sooner.
    g_exec.signal_task(h, kSignals);
    run_a_block(r);
    CHECK(!h_again);
    dos_list_call(dos_lvo::UnLockDosList, kListWrite);
    unlocked = true;
    run_a_block(r);  // h, then c's Forbid takes effect
    CHECK(h_again);
    CHECK(forbade);
    CHECK(!logged_containing("Forbid went ahead"));
    ask(Rescue::AllCores);
}

// Told to run tasks on the first processor alone, a writer of the DOS list
// on another leaves it in the middle of its change. The Forbid of the task
// on the first hands it the processor and takes effect once it let go.
void with_one_core_a_forbid_hands_the_processor_to_a_writer_that_moved(bool inline_forbid) {
    CoresRig m;
    Rig& r = m.r;
    const std::vector<u8> image = build_adf("Cores", false, {});
    dos_over(r, image);
    m.cores.now_us = 1000;
    bool unlocked = false;
    bool forbade = false;
    Body w_body = [&] {
        CHECK(m.cores.go(1));  // processor 1 takes the boot task
        // Back once the boot task, which writes the list, left processor 1.
        CHECK(on_own_stack(m, 1));
        CHECK_EQ(slot(0).state, TaskState::Ready);
        forbid_from(r, kSub + 0x40, inline_forbid);
        CHECK(unlocked);
        forbade = true;
        CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);
    };
    start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());
    CHECK_EQ(t_core, 1u);
    CHECK(dos_list_call(dos_lvo::LockDosList, kListWrite) != 0);
    ask(Rescue::OneCore);
    run_a_block(r);  // to processor 0, handed it by w's Forbid
    CHECK_EQ(t_core, 0u);
    CHECK(!forbade);
    dos_list_call(dos_lvo::UnLockDosList, kListWrite);
    unlocked = true;
    CHECK(g_exec.yield_in_native());
    CHECK(forbade);
    CHECK(!logged_containing("Forbid went ahead"));
    ask(Rescue::AllCores);
}

// A processor halted on its waiting task's stack is woken to leave it.
void a_halted_processor_past_the_limit_leaves_its_task() {
    CoresRig m;
    Rig& r = m.r;
    Body w_body = [&] {
        CHECK(m.cores.go(1));  // processor 1 takes the boot task, which waits
        CHECK(m.cores.halted[1]);
        CHECK_EQ(slot(0).stack_core, 1);
        m.cores.kicks.clear();
        ask(Rescue::OneCore);
        CHECK(m.cores.kicks_of(1) >= 1);
        CHECK(m.cores.go(1));
        CHECK(on_own_stack(m, 1));
        CHECK_EQ(slot(0).stack_core, -1);
        CHECK_EQ(slot(0).state, TaskState::Waiting);
        CHECK(on_list(r, TaskWait, m.boot));
        g_exec.signal_task(m.boot, 0x10000);
        CHECK(g_exec.yield_in_native());
        check::fail(__FILE__, __LINE__, "the boot task gave this processor back");
    };
    m.cores.input = true;
    start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());
    // On processor 1.
    CHECK_EQ(wait_signals(r, 0x10000), ExitReason::Halt);
    CHECK_EQ(r.cpu().d[0], 0x10000u);
    CHECK_EQ(t_core, 0u);
    CHECK_EQ(slot(0).core, 0);
    CHECK(!logged_containing("every task waits"));
}

// A task that holds Forbid or Disable stays where it is, the only one that
// runs, until it lets go. The request reaches the processor that keeps the
// others out through the translator, as the monitor's interrupt has it.
void a_processor_past_the_limit_moves_once_its_task_lets_the_others_in(u32 hold, u32 let_go) {
    CoresRig m;
    Rig& r = m.r;
    Body w_body = [&] {
        CHECK(m.cores.go(1));  // processor 1 takes the boot task
        CHECK(on_own_stack(m, 1));
        CHECK(g_exec.yield_in_native());
        check::fail(__FILE__, __LINE__, "the boot task gave this processor back");
    };
    start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());
    // On processor 1.
    CHECK_EQ(r.exec(hold), ExitReason::Halt);
    CHECK(owner(m, 1));
    bool asked = false;
    g_exec.set_rescue_source(
        [](void* ctx) {
            if (!std::exchange(*static_cast<bool*>(ctx), true)) {
                g_exec.request_rescue(Rescue::OneCore, 0, 0);
            }
        },
        &asked);
    g_jit.raise_attention();
    run_a_block(r);
    g_exec.set_rescue_source(nullptr, nullptr);
    CHECK(g_exec.one_core());
    CHECK(!g_exec.yield_in_native());
    run_a_block(r);
    CHECK_EQ(t_core, 1u);
    CHECK_EQ(slot(0).core, 1);
    CHECK(owner(m, 1));
    CHECK_EQ(r.exec(let_go), ExitReason::Halt);
    run_a_block(r);
    CHECK_EQ(t_core, 0u);
    CHECK_EQ(slot(0).core, 0);
    CHECK(nobody_owns(m));
}

// A patch run holds the switch off until it ends.
void a_patch_run_on_a_processor_past_the_limit_ends_before_it_moves() {
    CoresRig m;
    Rig& r = m.r;
    Body w_body = [&] {
        CHECK(m.cores.go(1));  // processor 1 takes the boot task
        CHECK(g_exec.yield_in_native());
        check::fail(__FILE__, __LINE__, "the boot task gave this processor back");
    };
    start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());
    ExecTest::hold_switches(g_exec, 1);
    ask(Rescue::OneCore);
    run_a_block(r);
    CHECK_EQ(t_core, 1u);
    ExecTest::hold_switches(g_exec, 0);
    run_a_block(r);
    CHECK_EQ(t_core, 0u);
}

// A yield on a processor past the limit moves the task, which let_run there
// gives to no other.
void a_yield_on_a_processor_past_the_limit_leaves_it() {
    CoresRig m;
    Rig& r = m.r;
    Body none = [] {};
    Body w_body = [&] {
        CHECK(m.cores.go(1));  // processor 1 takes the boot task
        CHECK(on_own_stack(m, 1));
        CHECK(g_exec.yield_in_native());  // n runs to its end, then the boot task
        check::fail(__FILE__, __LINE__, "the boot task gave this processor back");
    };
    start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());
    ask(Rescue::OneCore);
    const u32 n_task = start_native(r, "n", none);
    // Its creator's processor is past the limit: the first one starts it.
    CHECK_EQ(slot(slot_of(n_task)).start_core, 0);
    CHECK(!g_exec.let_run(n_task));
    CHECK_EQ(slot(slot_of(n_task)).state, TaskState::Ready);
    CHECK(g_exec.yield_in_native());
    CHECK_EQ(t_core, 0u);
    CHECK_EQ(slot_of(n_task), -1);
}

// A wait for a key, on a processor already past the limit or one that is put
// past it while it halts, goes on on the first one.
void a_key_wait_leaves_a_processor_past_the_limit(bool while_halted) {
    CoresRig m;
    Rig& r = m.r;
    Body w_body = [&] {
        CHECK(m.cores.go(1));  // processor 1 takes the boot task
        if (while_halted) {
            CHECK(m.cores.halted[1]);
            ask(Rescue::OneCore);
            CHECK(m.cores.go(1));
        }
        CHECK(on_own_stack(m, 1));
        CHECK_EQ(slot(0).state, TaskState::Ready);
        CHECK(on_list(r, TaskReady, m.boot));
        CHECK(g_exec.yield_in_native());
        check::fail(__FILE__, __LINE__, "the boot task gave this processor back");
    };
    m.cores.input = true;
    start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());
    if (!while_halted) {
        ask(Rescue::OneCore);
    }
    CHECK(g_exec.idle_unlocked());
    CHECK_EQ(t_core, 0u);
    CHECK_EQ(slot(0).core, 0);
    CHECK_EQ(r.get8(m.boot + TC_STATE), TS_RUN);
    CHECK(!on_list(r, TaskReady, m.boot));
}

// A sleeping task and a suspended one leave too, and go on once their wait is
// over.
void a_wait_leaves_a_processor_past_the_limit(bool suspended) {
    CoresRig m;
    Rig& r = m.r;
    m.cores.input = true;
    m.cores.now_us = 1;  // 0 is no clock
    Body w_body = [&] {
        CHECK(m.cores.go(1));  // processor 1 takes the boot task, which waits
        CHECK(m.cores.halted[1]);
        ask(Rescue::OneCore);
        CHECK(m.cores.go(1));
        CHECK(on_own_stack(m, 1));
        CHECK_EQ(slot(0).stack_core, -1);
        if (suspended) {
            g_exec.request_rescue(Rescue::Resume, 0, m.boot);
            g_exec.run_rescue();
        } else {
            m.cores.now_us += 2000;
        }
        CHECK(g_exec.yield_in_native());
        check::fail(__FILE__, __LINE__, "the boot task gave this processor back");
    };
    start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());
    if (suspended) {
        g_exec.request_rescue(Rescue::Suspend, 0, m.boot);
        g_exec.run_rescue();
        run_a_block(r);
    } else {
        g_exec.sleep_us(1000);
    }
    CHECK_EQ(t_core, 0u);
    CHECK_EQ(slot(0).core, 0);
    CHECK_EQ(slot(0).state, TaskState::Running);
}

// What the monitor shows of where each task runs and last ran.
void task_info_names_the_processor_of_a_task() {
    CoresRig m;
    Rig& r = m.r;
    u32 w_task = 0;
    Body none = [] {};
    Body w_body = [&] {
        CHECK(m.cores.go(1));  // processor 1 takes the boot task
        wait_signals(r, 0x10000);
    };
    w_task = start_native(r, "w", w_body);
    TaskInfo info;
    CHECK(g_exec.task_info(static_cast<u32>(slot_of(w_task)), info));
    CHECK_EQ(info.core, -1);
    CHECK_EQ(info.last_core, -1);
    CHECK(g_exec.yield_in_native());
    CHECK(g_exec.task_info(0, info));
    CHECK_EQ(info.core, 1);
    CHECK_EQ(info.last_core, 1);
    CHECK(g_exec.task_info(static_cast<u32>(slot_of(w_task)), info));
    CHECK_EQ(info.core, 0);
    CHECK_EQ(info.last_core, 0);
    start_native(r, "x", none, -1);
    CHECK(m.cores.go(0));  // w waits there
    CHECK(g_exec.task_info(static_cast<u32>(slot_of(w_task)), info));
    CHECK_EQ(info.core, -1);
    CHECK_EQ(info.last_core, 0);
}

// --- processors in parallel ----------------------------------------------

// 68000 code put together a word at a time.
class Program {
public:
    explicit Program(u32 at) : at_(at) {}

    u32 here() const { return at_ + 2 * static_cast<u32>(words_.size()); }

    void op(std::initializer_list<u16> words) {
        words_.insert(words_.end(), words);
    }

    // An instruction whose last operand is a long, an address or a value.
    void with_long(u16 opcode, u32 value) {
        op({opcode, static_cast<u16>(value >> 16), static_cast<u16>(value)});
    }

    // JSR -lvo(A6)
    void jsr(u32 lvo) { op({0x4EAE, disp(lvo)}); }

    // A Bcc.W or DBcc back to target.
    void back(u16 opcode, u32 target) {
        op({opcode});
        op({static_cast<u16>(target - here())});
    }

    // A Bcc.W ahead, to where land is told it ends.
    u32 ahead(u16 opcode) {
        op({opcode, 0});
        return static_cast<u32>(words_.size()) - 1;
    }

    void land(u32 branch) {
        words_[branch] = static_cast<u16>(here() - (at_ + 2 * branch));
    }

    void write(Rig& r) const {
        for (u32 i = 0; i < words_.size(); ++i) {
            r.put16(at_ + 2 * i, words_[i]);
        }
    }

private:
    u32 at_;
    std::vector<u16> words_;
};

// What the tasks of the parallel test share, each at a long of its own.
struct Cells {
    u32 base;
    u32 canary() const { return base; }
    u32 guarded() const { return base + 4; }
    u32 in_semaphore() const { return base + 8; }
    u32 failed() const { return base + 12; }
    u32 finished() const { return base + 16; }
    u32 stop() const { return base + 20; }
    u32 boot() const { return base + 24; }
    u32 pings() const { return base + 28; }
    u32 partner(u32 which) const { return base + 32 + 4 * which; }
    u32 victim(u32 which) const { return base + 40 + 4 * which; }
    u32 semaphore() const { return base + 64; }
};

constexpr u32 kPing = 0x10000;

// Adds one to the long at finished under Forbid, signals the boot task and
// returns.
void end_program_code(Program& p, const Cells& c) {
    p.jsr(exec_lvo::Forbid);
    p.with_long(0x52B9, c.finished());     // ADDQ.L #1,finished
    p.jsr(exec_lvo::Permit);
    p.with_long(0x2279, c.boot());         // MOVEA.L boot,A1
    p.with_long(0x203C, SIGBREAKF_CTRL_C);  // MOVE.L #Ctrl+C,D0
    p.jsr(exec_lvo::Signal);
    p.op({0x4E75});  // RTS
}

// Many times over: looks that ThisTask is its own, adds one to guarded under
// Forbid and under the inline DISABLE, while the canary another task counts up
// must stand still, and adds one to in_semaphore under a semaphore.
void forbidder_code(Rig& r, u32 at, const Cells& c, u32 rounds) {
    Program p(at);
    p.op({0x2C78, 0x0004});  // MOVEA.L 4.W,A6
    p.op({0x93C9});          // SUBA.L A1,A1
    p.jsr(exec_lvo::FindTask);
    p.op({0x2A40});                                  // MOVEA.L D0,A5
    p.op({0x3E3C, static_cast<u16>(rounds - 1)});    // MOVE.W #rounds-1,D7
    const u32 loop = p.here();
    p.op({0xBBEE, ThisTask});  // CMPA.L ThisTask(A6),A5
    const u32 not_me = p.ahead(0x6600);
    const auto unmoved = [&](u32 add_to) {
        p.with_long(0x2239, c.canary());  // MOVE.L canary,D1
        p.op({0x7414});                   // MOVEQ #20,D2
        p.back(0x51CA, p.here());         // DBRA D2,itself
        p.with_long(0x52B9, add_to);      // ADDQ.L #1,add_to
        p.with_long(0xB2B9, c.canary());  // CMP.L canary,D1
        return p.ahead(0x6600);
    };
    p.jsr(exec_lvo::Forbid);
    const u32 moved_forbidden = unmoved(c.guarded());
    p.jsr(exec_lvo::Permit);
    p.op({0x522E, IDNestCnt});  // ADDQ.B #1,IDNestCnt(A6)
    const u32 moved_disabled = unmoved(c.guarded());
    p.op({0x532E, IDNestCnt});  // SUBQ.B #1,IDNestCnt(A6)
    p.with_long(0x41F9, c.semaphore());  // LEA semaphore,A0
    p.jsr(exec_lvo::ObtainSemaphore);
    p.with_long(0x2239, c.in_semaphore());  // MOVE.L in_semaphore,D1
    p.op({0x5281});                         // ADDQ.L #1,D1
    p.with_long(0x23C1, c.in_semaphore());  // MOVE.L D1,in_semaphore
    p.with_long(0x41F9, c.semaphore());
    p.jsr(exec_lvo::ReleaseSemaphore);
    p.back(0x51CF, loop);  // DBRA D7,loop
    const u32 done = p.here();
    end_program_code(p, c);
    p.land(not_me);
    p.land(moved_forbidden);
    p.land(moved_disabled);
    p.with_long(0x52B9, c.failed());  // ADDQ.L #1,failed
    p.back(0x6000, done);             // BRA done
    p.write(r);
}

// Counts the canary up until told to stop.
void canary_code(Rig& r, u32 at, const Cells& c) {
    Program p(at);
    const u32 loop = p.here();
    p.with_long(0x52B9, c.canary());  // ADDQ.L #1,canary
    p.with_long(0x4AB9, c.stop());    // TST.L stop
    p.back(0x6700, loop);             // BEQ loop
    p.op({0x4E75});
    p.write(r);
}

// One of a pair that signal each other in turn, the first first, each adding
// one to pings in its turn.
void ping_code(Rig& r, u32 at, const Cells& c, u32 which, u32 rounds) {
    Program p(at);
    p.op({0x2C78, 0x0004});
    p.op({0x3E3C, static_cast<u16>(rounds - 1)});
    const u32 loop = p.here();
    const auto signal = [&] {
        p.with_long(0x2279, c.partner(which));  // MOVEA.L partner,A1
        p.with_long(0x203C, kPing);
        p.jsr(exec_lvo::Signal);
    };
    const auto wait = [&] {
        p.with_long(0x203C, kPing);
        p.jsr(exec_lvo::Wait);
    };
    const auto count = [&] { p.with_long(0x52B9, c.pings()); };  // ADDQ.L #1,pings
    if (which == 0) {
        signal();
        wait();
        count();
    } else {
        wait();
        count();
        signal();
    }
    p.back(0x51CF, loop);
    end_program_code(p, c);
    p.write(r);
}

// Counts its own long up for good.
void victim_code(Rig& r, u32 at, u32 counter) {
    Program p(at);
    const u32 loop = p.here();
    p.with_long(0x52B9, counter);  // ADDQ.L #1,counter
    p.back(0x6000, loop);          // BRA loop
    p.write(r);
}

// Tasks run on four processors at once, moving between them: Forbid and
// Disable stop all others, semaphores and signals work across processors, a
// library's Open is guarded, and tasks suspended, removed or ended from
// another processor run no further. A lost wake leaves it stuck.
void tasks_run_on_processors_in_parallel(u32 processors) {
    RigOn<ThreadProcessors> m(processors);
    Rig& r = m.r;
    constexpr u32 kForbidders = 3;
    constexpr u32 kRounds = 400;
    constexpr u32 kPingRounds = 400;
    constexpr u32 kOpens = 100;
    constexpr u32 kCodeBytes = 512;

    const Cells c{g_exec.raw_alloc(256, MEMF_PUBLIC | MEMF_CLEAR)};
    CHECK(c.base != 0);
    r.put32(c.boot(), m.boot);
    const u32 code = g_exec.raw_alloc(8 * kCodeBytes, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(code != 0);
    const u32 spin = code;
    r.code(spin, {0x343C, 500, 0x51CA, 0xFFFE, 0x4EF8, 0x0400});  // MOVE.W #500,D2 ; DBRA
    forbidder_code(r, code + kCodeBytes, c, kRounds);
    canary_code(r, code + 2 * kCodeBytes, c);
    ping_code(r, code + 3 * kCodeBytes, c, 0, kPingRounds);
    ping_code(r, code + 4 * kCodeBytes, c, 1, kPingRounds);
    victim_code(r, code + 5 * kCodeBytes, c.victim(0));
    victim_code(r, code + 6 * kCodeBytes, c.victim(1));
    g_jit.flush();

    // A library whose Open finds the canary standing still.
    struct Guard {
        const Cells* cells;
        u32 opens = 0;
        u32 moved = 0;
    } guard{&c};
    const NativeVector vectors[] = {{[](void* ctx, Machine& mm) {
                                         Guard& g = *static_cast<Guard*>(ctx);
                                         u32 before = 0;
                                         u32 after = 0;
                                         mm.mem.read32(g.cells->canary(), before);
                                         for (u32 i = 0; i < 2000; ++i) {
                                             asm volatile("pause" : : : "memory");
                                         }
                                         mm.mem.read32(g.cells->canary(), after);
                                         ++g.opens;
                                         g.moved += before != after;
                                         native::set_result(mm, mm.cpu.a[6]);
                                     },
                                     "Open"}};
    CHECK(g_exec.make_native_library("guard.library", 1, vectors, 1, &guard) != 0);

    Body opener_body = [&] {
        for (u32 i = 0; i < kOpens; ++i) {
            const u32 library = g_exec.open_library("guard.library", 0);
            g_exec.close_library(library);
            g_jit.call_guest(spin + 0x100, 1000);
            r.cpu().exit = ExitReason::None;
        }
        from_cpp(exec_lvo::Forbid);
        r.put32(c.finished(), r.get32(c.finished()) + 1);
        from_cpp(exec_lvo::Permit);
        g_exec.signal_task(m.boot, SIGBREAKF_CTRL_C);
    };
    r.code(spin + 0x100, {0x343C, 200, 0x51CA, 0xFFFE, 0x4E75});

    const auto spin_until = [&](auto done) {
        while (!done()) {
            CHECK_EQ(r.go(spin), ExitReason::Halt);
        }
    };
    const auto frozen = [&](u32 counter) {
        const u32 before = r.get32(counter);
        for (u32 i = 0; i < 20; ++i) {
            CHECK_EQ(r.go(spin), ExitReason::Halt);
        }
        return r.get32(counter) == before;
    };

    std::function<void()> scenario = [&] {
        r.cpu().a[0] = c.semaphore();
        CHECK_EQ(r.exec(exec_lvo::InitSemaphore), ExitReason::Halt);
        for (u32 i = 0; i < kForbidders; ++i) {
            start_code(r, "forbidder", code + kCodeBytes);
        }
        start_code(r, "canary", code + 2 * kCodeBytes);
        const u32 ping = start_code(r, "ping", code + 3 * kCodeBytes);
        const u32 pong = start_code(r, "pong", code + 4 * kCodeBytes);
        r.put32(c.partner(0), pong);
        r.put32(c.partner(1), ping);
        start_native(r, "opener", opener_body);

        // A spinner suspended, resumed and removed while it runs elsewhere.
        const u32 victim = start_code(r, "victim", code + 5 * kCodeBytes);
        const i32 v = slot_of(victim);
        spin_until([&] { return r.get32(c.victim(0)) > 1000; });
        g_exec.request_rescue(Rescue::Suspend, static_cast<u32>(v), victim);
        g_exec.run_rescue();
        CHECK(frozen(c.victim(0)));
        const u32 held = r.get32(c.victim(0));
        g_exec.request_rescue(Rescue::Resume, static_cast<u32>(v), victim);
        g_exec.run_rescue();
        spin_until([&] { return r.get32(c.victim(0)) > held; });
        r.cpu().a[1] = victim;
        CHECK_EQ(r.exec(exec_lvo::RemTask), ExitReason::Halt);
        CHECK(frozen(c.victim(0)));

        // Another one ended as the monitor's interrupt asks for it.
        const u32 other = start_code(r, "victim", code + 6 * kCodeBytes);
        const i32 o = slot_of(other);
        spin_until([&] { return r.get32(c.victim(1)) > 1000; });
        std::thread monitor(
            [&] { g_exec.request_rescue(Rescue::End, static_cast<u32>(o), other); });
        monitor.join();
        spin_until([&] { return g_exec.scheduler().find(other) < 0; });
        CHECK(frozen(c.victim(1)));

        // The forbidders, the pair and the opener end.
        while (r.get32(c.finished()) < kForbidders + 3) {
            CHECK_EQ(wait_signals(r, SIGBREAKF_CTRL_C), ExitReason::Halt);
        }
        r.put32(c.stop(), 1);
        spin_until([&] { return g_exec.scheduler().active_count() == 1; });
        m.cores.finish();
    };

    std::signal(SIGALRM, stuck);
    alarm(120);
    m.cores.run_threads(scenario);
    alarm(0);

    CHECK_EQ(r.get32(c.failed()), 0u);
    CHECK_EQ(r.get32(c.guarded()), kForbidders * kRounds * 2);
    CHECK_EQ(r.get32(c.in_semaphore()), kForbidders * kRounds);
    CHECK_EQ(r.get32(c.pings()), 2 * kPingRounds);
    CHECK_EQ(guard.opens, kOpens);
    CHECK_EQ(guard.moved, 0u);
    CHECK(m.cores.moves() > 0);
    CHECK(!logged_containing("every task waits"));
    CHECK(logged("exec: removing victim") || logged("exec: ending victim"));
}

// The processors but the first are taken out of use and given back again and
// again while tasks hold each other to Forbid, Disable, semaphores and
// signals: those stay exact, no wake is lost, and with the first processor
// alone every task soon runs there.
void processors_come_and_go_while_tasks_run() {
    RigOn<ThreadProcessors> m(4);
    Rig& r = m.r;
    constexpr u32 kForbidders = 3;
    constexpr u32 kRounds = 600;
    constexpr u32 kPingRounds = 600;
    constexpr u32 kCodeBytes = 512;

    const Cells c{g_exec.raw_alloc(256, MEMF_PUBLIC | MEMF_CLEAR)};
    CHECK(c.base != 0);
    r.put32(c.boot(), m.boot);
    const u32 code = g_exec.raw_alloc(8 * kCodeBytes, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(code != 0);
    const u32 spin = code;
    r.code(spin, {0x343C, 500, 0x51CA, 0xFFFE, 0x4EF8, 0x0400});  // MOVE.W #500,D2 ; DBRA
    forbidder_code(r, code + kCodeBytes, c, kRounds);
    canary_code(r, code + 2 * kCodeBytes, c);
    ping_code(r, code + 3 * kCodeBytes, c, 0, kPingRounds);
    ping_code(r, code + 4 * kCodeBytes, c, 1, kPingRounds);
    g_jit.flush();

    // Waits as the kernel's key wait does: yields, and halts with nothing to
    // yield to.
    Body sleeper_body = [&] {
        while (r.get32(c.finished()) < kForbidders + 2) {
            if (!g_exec.yield_in_native()) {
                (void)g_exec.idle_unlocked();
            }
        }
        from_cpp(exec_lvo::Forbid);
        r.put32(c.finished(), r.get32(c.finished()) + 1);
        from_cpp(exec_lvo::Permit);
        g_exec.signal_task(m.boot, SIGBREAKF_CTRL_C);
    };

    // Whether no task is on, or waits for, any processor but the first.
    const auto all_on_the_first = [] {
        for (u32 i = 0; i < g_exec.scheduler().size(); ++i) {
            const Scheduler::Slot& s = g_exec.scheduler().slot(i);
            if (s.state != TaskState::Free && s.state != TaskState::Removed &&
                (s.core > 0 || s.stack_core > 0 || s.start_core > 0)) {
                return false;
            }
        }
        return true;
    };
    u32 rounds_alone = 0;

    std::function<void()> scenario = [&] {
        r.cpu().a[0] = c.semaphore();
        CHECK_EQ(r.exec(exec_lvo::InitSemaphore), ExitReason::Halt);
        for (u32 i = 0; i < kForbidders; ++i) {
            start_code(r, "forbidder", code + kCodeBytes);
        }
        start_code(r, "canary", code + 2 * kCodeBytes);
        const u32 ping = start_code(r, "ping", code + 3 * kCodeBytes);
        const u32 pong = start_code(r, "pong", code + 4 * kCodeBytes);
        r.put32(c.partner(0), pong);
        r.put32(c.partner(1), ping);
        start_native(r, "sleeper", sleeper_body);

        while (r.get32(c.finished()) < kForbidders + 3) {
            ask(Rescue::OneCore);
            while (!all_on_the_first()) {
                CHECK_EQ(r.go(spin), ExitReason::Halt);
            }
            for (u32 i = 0; i < 4; ++i) {
                CHECK_EQ(r.go(spin), ExitReason::Halt);
                CHECK(all_on_the_first());
            }
            CHECK_EQ(t_core, 0u);
            ++rounds_alone;
            ask(Rescue::AllCores);
            for (u32 i = 0; i < 8; ++i) {
                CHECK_EQ(r.go(spin), ExitReason::Halt);
            }
        }
        r.put32(c.stop(), 1);
        while (g_exec.scheduler().active_count() != 1) {
            CHECK_EQ(r.go(spin), ExitReason::Halt);
        }
        m.cores.finish();
    };

    std::signal(SIGALRM, stuck);
    alarm(120);
    m.cores.run_threads(scenario);
    alarm(0);

    CHECK_EQ(r.get32(c.failed()), 0u);
    CHECK_EQ(r.get32(c.guarded()), kForbidders * kRounds * 2);
    CHECK_EQ(r.get32(c.in_semaphore()), kForbidders * kRounds);
    CHECK_EQ(r.get32(c.pings()), 2 * kPingRounds);
    CHECK(rounds_alone > 1);
    CHECK(m.cores.moves() > 0);
    CHECK(m.cores.lock_halts() > 0);
    CHECK(!logged_containing("every task waits"));
}

// Two tasks take turns on two processors, each halting while the other runs:
// a wake lost between a processor's last look and its halt leaves them stuck.
void tasks_wake_each_other_across_processors() {
    RigOn<ThreadProcessors> m(3);
    Rig& r = m.r;
    constexpr u32 kRounds = 3000;
    const Cells c{g_exec.raw_alloc(256, MEMF_PUBLIC | MEMF_CLEAR)};
    CHECK(c.base != 0);
    r.put32(c.boot(), m.boot);
    const u32 code = g_exec.raw_alloc(1024, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(code != 0);
    ping_code(r, code, c, 0, kRounds);
    ping_code(r, code + 512, c, 1, kRounds);
    g_jit.flush();
    std::function<void()> scenario = [&] {
        const u32 ping = start_code(r, "ping", code);
        const u32 pong = start_code(r, "pong", code + 512);
        r.put32(c.partner(0), pong);
        r.put32(c.partner(1), ping);
        while (r.get32(c.finished()) < 2) {
            CHECK_EQ(wait_signals(r, SIGBREAKF_CTRL_C), ExitReason::Halt);
        }
        m.cores.finish();
    };
    std::signal(SIGALRM, stuck);
    alarm(120);
    m.cores.run_threads(scenario);
    alarm(0);
    CHECK_EQ(r.get32(c.pings()), 2 * kRounds);
    CHECK(!logged_containing("every task waits"));
}

// Tasks that work in the floating-point registers of a 68040, each with a
// rounding mode of its own, while they are preempted and move between
// processors: each comes to what its work gives with nothing else running.
void each_task_keeps_its_floating_point_unit() {
    RigOn<ThreadProcessors> m(3, CpuModel::M68040);
    Rig& r = m.r;
    constexpr u32 kTasks = 6;
    constexpr u32 kBytes = 128;
    constexpr u32 kResult = 32;
    const u32 code = g_exec.raw_alloc((2 * kTasks + 1) * kBytes, MEMF_PUBLIC | MEMF_CLEAR);
    const u32 results = g_exec.raw_alloc(2 * kTasks * kResult + 4, MEMF_PUBLIC | MEMF_CLEAR);
    CHECK(code != 0 && results != 0);
    const u32 finished = results + 2 * kTasks * kResult;
    const u32 spin = code + 2 * kTasks * kBytes;
    r.code(spin, {0x343C, 500, 0x51CA, 0xFFFE, 0x4EF8, 0x0400});  // MOVE.W #500,D2 ; DBRA
    // The work of a task, for it and for the boot task, which returns to the
    // test instead of ending.
    const auto work = [&](u32 i, bool alone) {
        const u32 n = alone ? kTasks + i : i;
        const u32 result = results + n * kResult;
        const u32 end = r.code(code + n * kBytes, {
                    // fmove.l #mode,fpcr ; fmove.w #i+2,fp7 ; fmove.w #1,fp2
                    // fmove.w #0,fp3 ; move.w #4000,d1
                    // 1: fadd.x fp7,fp2 ; fsqrt.x fp2 ; fmul.x fp7,fp2
                    // fdiv.w #3,fp2 ; fadd.x fp2,fp3 ; dbra d1,1b
                    // move.l #result,a0 ; fmovem.x fp2-fp3,(a0)
                    // fmove.l fpcr,24(a0)
                    0xF23C, 0x9000, 0, static_cast<u16>((i & 3) << 4), 0xF23C, 0x5380,
                    static_cast<u16>(i + 2), 0xF23C, 0x5100, 0x0001, 0xF23C, 0x5180, 0x0000,
                    0x323C, 0x0FA0, 0xF200, 0x1D22, 0xF200, 0x0904, 0xF200, 0x1D23, 0xF23C,
                    0x5120, 0x0003, 0xF200, 0x09A2, 0x51C9, 0xFFE8, 0x207C,
                    static_cast<u16>(result >> 16), static_cast<u16>(result), 0xF210, 0xF030,
                    0xF228, 0xB000, 0x0018});
        if (alone) {
            r.code(end, {0x4EF8, 0x0400});
        } else {
            // ADDQ.L #1,finished ; RTS
            r.code(end, {0x52B9, static_cast<u16>(finished >> 16), static_cast<u16>(finished),
                         0x4E75});
        }
    };
    for (u32 i = 0; i < kTasks; ++i) {
        work(i, false);
        work(i, true);
    }
    g_jit.flush();
    std::function<void()> scenario = [&] {
        for (u32 i = 0; i < kTasks; ++i) {
            CHECK_EQ(r.go(code + (kTasks + i) * kBytes), ExitReason::Halt);
        }
        for (u32 i = 0; i < kTasks; ++i) {
            start_code(r, "float", code + i * kBytes);
        }
        while (r.get32(finished) < kTasks || g_exec.scheduler().active_count() != 1) {
            CHECK_EQ(r.go(spin), ExitReason::Halt);
        }
        m.cores.finish();
    };
    std::signal(SIGALRM, stuck);
    alarm(120);
    m.cores.run_threads(scenario);
    alarm(0);
    for (u32 i = 0; i < kTasks; ++i) {
        const u32 result = results + i * kResult;
        for (u32 at = 0; at < 28; at += 4) {
            CHECK_EQ(r.get32(result + at), r.get32(result + kTasks * kResult + at));
        }
        CHECK_EQ(r.get32(result + 24), (i & 3) << 4);
        CHECK(i == 0 || r.get32(result + 16) != r.get32(results + 16));
    }
    CHECK(m.cores.moves() > 0);
}

// A yield from C++ that works on holding the lock lets a processor that waits
// for it have it, also with nothing to switch to, unless this one keeps the
// others out. What waiting came to is counted.
void a_yield_lets_a_waiting_processor_in() {
    CoresRig m;
    Rig& r = m.r;
    m.cores.input = true;
    const Exec::LockStats before = g_exec.lock_stats();
    CHECK_EQ(before.waits, 0u);
    m.cores.run(1);  // it comes for the lock and waits
    CHECK_EQ(m.cores.halts[1], 0u);

    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    CHECK(!g_exec.yield_in_native());
    CHECK_EQ(m.cores.halts[1], 0u);
    CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);

    m.cores.now_us += 250;
    CHECK(!g_exec.yield_in_native());
    // It took the lock, found nothing to run and halted.
    CHECK_EQ(m.cores.halts[1], 1u);
    CHECK(m.cores.halted[1]);
    CHECK(m.cores.lock.held_by(0));
    CHECK_EQ(find_task(r), m.boot);
    const Exec::LockStats after = g_exec.lock_stats();
    CHECK_EQ(after.waits, 1u);
    CHECK_EQ(after.waited_us, 250u);
    CHECK_EQ(after.longest_us, 250u);
    CHECK(after.takes >= before.takes + 2);

    // With nobody waiting a yield keeps the lock.
    CHECK(!g_exec.yield_in_native());
    CHECK_EQ(g_exec.lock_stats().takes, after.takes);
}

// A processor that finds the lock held looks for it a while, then halts until
// the release that names it kicks it.
void a_wait_for_the_lock_halts_after_a_short_look() {
    CoresRig m;
    m.cores.input = true;
    m.cores.run(1);  // it comes for the lock, which processor 0 holds
    m.cores.now_us += 49;
    m.cores.run(1);
    CHECK_EQ(m.cores.parks[1], 0u);
    CHECK(g_exec.waits_for_lock(1));
    CHECK(!g_exec.waits_for_lock(0));
    m.cores.now_us += 1;
    m.cores.run(1);
    CHECK(m.cores.parked[1]);
    CHECK(g_exec.waits_for_lock(1));
    CHECK_EQ(m.cores.slowings[1], 0u);
    m.cores.kicks.clear();
    ExecTest::release(g_exec);
    CHECK_EQ(m.cores.kicks_of(1), 1u);
    m.cores.run(1);
    CHECK(m.cores.halted[1]);  // it had the lock, found nothing and halted
    CHECK(!g_exec.waits_for_lock(1));
    CHECK_EQ(g_exec.lock_stats().waits, 1u);
    CHECK_EQ(g_exec.lock_stats().longest_us, 50u);
    CHECK(ExecTest::acquire(g_exec));
}

// A processor a release named looks for the lock again before it halts for it
// anew, as it is likely to be let go again soon. One an interrupt woke does
// not.
void a_processor_a_release_names_looks_again() {
    CoresRig m;
    m.cores.input = true;
    m.cores.run(1);
    m.cores.now_us += 50;
    m.cores.run(1);
    ExecTest::release(g_exec);
    CHECK(ExecTest::acquire(g_exec));  // back before the other woke
    m.cores.run(1);
    CHECK(!m.cores.parked[1]);
    CHECK_EQ(m.cores.parks[1], 1u);
    m.cores.now_us += 50;
    m.cores.run(1);
    CHECK(m.cores.parked[1]);
    m.cores.run(1);  // an interrupt, such as its tick
    CHECK(m.cores.parked[1]);
    CHECK_EQ(m.cores.parks[1], 3u);
    ExecTest::release(g_exec);
    m.cores.run(1);
    CHECK(m.cores.halted[1]);
    CHECK(ExecTest::acquire(g_exec));
}

// Behind an owner there is nothing to look for: the processor halts at once,
// again after each interrupt, and only the release after the owner gave that up
// wakes it.
void a_wait_behind_an_owner_halts_at_once() {
    CoresRig m;
    Rig& r = m.r;
    m.cores.input = true;
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    m.cores.run(1);
    CHECK(m.cores.parked[1]);
    CHECK_EQ(m.cores.parks[1], 1u);
    m.cores.kicks.clear();
    ExecTest::release(g_exec);
    CHECK_EQ(m.cores.kicks_of(1), 0u);
    CHECK(ExecTest::acquire(g_exec));
    m.cores.run(1);  // an interrupt, such as its tick
    CHECK(m.cores.parked[1]);
    CHECK_EQ(m.cores.parks[1], 2u);
    CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);
    ExecTest::release(g_exec);
    CHECK(m.cores.kicks_of(1) >= 1);
    m.cores.run(1);
    CHECK(m.cores.halted[1]);
    CHECK(ExecTest::acquire(g_exec));
}

// A release between a processor's last look at the lock and its halt for it
// ends the halt before it begins.
void a_release_before_the_halt_for_the_lock_is_not_lost() {
    CoresRig m;
    m.cores.input = true;
    m.cores.run(1);
    m.cores.before_park = [&] {
        t_core = 0;
        ExecTest::release(g_exec);
        t_core = 1;
    };
    m.cores.now_us += 50;
    m.cores.run(1);
    CHECK_EQ(m.cores.parks[1], 1u);
    CHECK(!m.cores.parked[1]);
    CHECK(m.cores.halted[1]);  // it had the lock
    CHECK(ExecTest::acquire(g_exec));
}

// A processor that lets go of the lock and takes it back before the one that
// waits looks has it every time, until that one has waited long: then it comes
// next.
void a_processor_that_waited_long_has_the_lock_next() {
    CoresRig m;
    m.cores.input = true;
    m.cores.run(1);
    for (u32 turn = 0; turn < 3; ++turn) {
        m.cores.now_us += 300;
        ExecTest::release(g_exec);
        CHECK(ExecTest::acquire(g_exec));
    }
    CHECK_EQ(m.cores.halts[1], 0u);
    m.cores.now_us += 100;
    m.cores.run(1);
    CHECK(m.cores.parked[1]);
    ExecTest::release(g_exec);
    CHECK(ExecTest::acquire(g_exec));
    CHECK_EQ(m.cores.halts[1], 1u);
    CHECK(m.cores.lock.held_by(0));
}

// The owner takes the lock back whoever has waited long, and that one has it
// once the owner is none.
void the_owner_waits_for_no_processor_that_waited_long() {
    CoresRig m;
    Rig& r = m.r;
    m.cores.input = true;
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    m.cores.run(1);
    m.cores.now_us += 5000;
    m.cores.run(1);
    CHECK(m.cores.parked[1]);
    ExecTest::release(g_exec);
    CHECK(ExecTest::acquire(g_exec));
    CHECK_EQ(m.cores.halts[1], 0u);
    CHECK(m.cores.parked[1]);
    CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);
    ExecTest::release(g_exec);
    CHECK(ExecTest::acquire(g_exec));
    CHECK_EQ(m.cores.halts[1], 1u);
}

// A yield lets in a processor that halts for the lock, also before it has
// waited long.
void a_yield_lets_a_processor_halted_for_the_lock_in() {
    CoresRig m;
    m.cores.input = true;
    m.cores.run(1);
    m.cores.now_us += 50;
    m.cores.run(1);
    CHECK(m.cores.parked[1]);
    CHECK(!g_exec.yield_in_native());
    CHECK_EQ(m.cores.halts[1], 1u);
    CHECK(m.cores.lock.held_by(0));
}

// A kick that comes while a processor halts for the lock ends that halt only
// until it looks again, and what it was kicked for is taken up once it has the
// lock.
void a_kick_during_a_halt_for_the_lock_is_not_lost() {
    CoresRig m;
    Rig& r = m.r;
    m.cores.input = true;
    Body w_body = [&] {
        CHECK_EQ(m.cores.kicks_of(1), 1u);  // the boot task is left for it
        CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
        m.cores.run(1);
        CHECK(m.cores.parked[1]);
        CHECK(!m.cores.slow[1]);
        ExecTest::kick(g_exec, 1);
        m.cores.run(1);
        CHECK(m.cores.parked[1]);
        CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);
        CHECK(m.cores.go(1));
        check::fail(__FILE__, __LINE__, "the boot task gave its processor back");
    };
    CHECK(m.cores.go(1));  // takes nothing, and halts
    m.cores.kicks.clear();
    start_native(r, "w", w_body);
    CHECK(g_exec.yield_in_native());
    CHECK_EQ(t_core, 1u);
    CHECK_EQ(slot(0).core, 1);
}

// A task removed while its processor halts for the lock runs no further: the
// processor takes the lock all the same, leaves the task, and keeps nobody out.
void a_task_removed_while_its_processor_waits_for_the_lock_goes() {
    CoresRig m;
    Rig& r = m.r;
    constexpr u32 kCounter = kData + 0x800;
    count_to(r, kSub, kCounter, 1000000);
    m.cores.input = true;
    const u32 p_task = start_code(r, "p", kSub);
    const i32 p = slot_of(p_task);
    m.cores.on_serialize = [&] { m.cores.run(1); };
    CHECK(g_exec.yield_in_native());  // p counts on processor 0, we on 1
    CHECK(g_jit.in_translated_code(0));
    CHECK_EQ(r.exec(exec_lvo::Forbid), ExitReason::Halt);
    CHECK(!g_jit.in_translated_code(0));
    m.cores.now_us += 5000;
    m.cores.run(0);
    CHECK(m.cores.parked[0]);
    CHECK(g_exec.waits_for_lock(0));
    r.cpu().a[1] = p_task;
    CHECK_EQ(r.exec(exec_lvo::RemTask), ExitReason::Halt);
    CHECK_EQ(slot(p).state, TaskState::Removed);
    CHECK(!m.cores.was_destroyed(static_cast<u32>(p)));
    CHECK_EQ(r.exec(exec_lvo::Permit), ExitReason::Halt);
    CHECK(m.cores.go(0));
    CHECK_EQ(r.get32(kCounter), 1u);
    CHECK(m.cores.was_destroyed(static_cast<u32>(p)));
    CHECK(m.cores.halted[0]);
    CHECK(!g_exec.waits_for_lock(0));
    CHECK(lets_in(m, 0));
}

// Requests an interrupt keeps are taken one at a time as run_rescue comes by.
void queued_rescue_requests_are_all_carried_out() {
    CoresRig m;
    Rig& r = m.r;
    Body body = [&] { wait_signals(r, 0x10000); };
    const u32 a = start_native(r, "a", body);
    const u32 b = start_native(r, "b", body);
    struct Queue {
        std::vector<std::pair<i32, u32>> waiting;
        static void take(void* ctx) {
            Queue& q = *static_cast<Queue*>(ctx);
            if (!q.waiting.empty()) {
                const auto next = q.waiting.front();
                q.waiting.erase(q.waiting.begin());
                g_exec.request_rescue(Rescue::Suspend, static_cast<u32>(next.first),
                                      next.second);
            }
        }
    } queue;
    queue.waiting = {{slot_of(a), a}, {slot_of(b), b}};
    g_exec.set_rescue_source(&Queue::take, &queue);
    g_exec.run_rescue();
    CHECK(slot(slot_of(a)).suspended);
    CHECK(!slot(slot_of(b)).suspended);
    g_exec.run_rescue();
    CHECK(slot(slot_of(b)).suspended);
    CHECK(queue.waiting.empty());
    g_exec.set_rescue_source(nullptr, nullptr);
}

// --- waiting for another task's load --------------------------------------

// A sleep with an exit set leaves the task as it was: it would not wait, and a
// task left Waiting would be queued once more by its next sleep. A turn of a
// wait outside any run sleeps all the same and leaves the exit where it was.
void a_sleep_with_an_exit_set_changes_nothing() {
    CoresRig m;
    Rig& r = m.r;
    m.cores.now_us = 1;  // 0 is no clock
    r.cpu().exit = ExitReason::Break;
    g_exec.sleep_us(1000);
    CHECK_EQ(slot(0).state, TaskState::Running);
    CHECK_EQ(r.get8(m.boot + TC_STATE), TS_RUN);
    CHECK(!on_list(r, TaskWait, m.boot));
    CHECK_EQ(r.cpu().exit, ExitReason::Break);

    m.cores.before_halt = [&] {
        m.cores.now_us += 2000;
        m.cores.interrupted = true;
    };
    CHECK(g_exec.sleep_turn(1000));
    CHECK_EQ(m.cores.halts[0], 1u);
    CHECK_EQ(slot(0).state, TaskState::Running);
    CHECK_EQ(r.cpu().exit, ExitReason::Break);
}

// What a task may open while another loads or makes it.
enum class Opened { Library, Device, Class };

// What comes to the task that waits for that: Ctrl+C or the monitor's End while
// its 68000 code opens, Ctrl+C while C++ opens outside any run, or nothing but
// an exit left from an earlier run.
enum class Comes { Break, End, BreakOutsideCode, LeftoverExit };

constexpr u32 kFinishLoad = 0x10000;

struct SlowLoad {
    NativeClassLibrary classes;
    u32 loads = 0;  // how often one began
};

// The load goes on only when told to, as one that waits for a disk.
void hold_load(void* ctx) {
    ++static_cast<SlowLoad*>(ctx)->loads;
    CHECK_EQ(g_exec.wait_for(kFinishLoad, ~u64(0)), kFinishLoad);
}

u32 make_slow_library(void* ctx) {
    hold_load(ctx);
    return g_exec.make_native_library("slow.library", kHombreLibVersion, nullptr, 0);
}

u32 make_slow_class(void* ctx, u32) {
    hold_load(ctx);
    return g_exec.raw_alloc(64, MEMF_PUBLIC | MEMF_CLEAR);
}

// Leaves slow.device in the list, with no file to unload.
bool load_slow_device(void* ctx, const char*, u32&) {
    static const NativeVector kOpen[] = {{[](void*, Machine&) {}, "Open"}};
    hold_load(ctx);
    CHECK(g_exec.make_native_device("slow.device", kHombreLibVersion, kOpen, 1, ctx) != 0);
    return false;
}

// Opens the slow thing in the running task, by its 68000 code or from C++:
// what it got, or 0.
u32 open_slow(Rig& r, Opened what, bool by_code) {
    const u32 name = r.str(kData + 0x600, what == Opened::Library  ? "slow.library"
                                          : what == Opened::Device ? "slow.device"
                                                                   : "slow.datatype");
    if (what != Opened::Device) {
        if (!by_code) {
            return g_exec.open_library(r.read_str(name).c_str(), 0);
        }
        r.cpu().a[1] = name;
        r.cpu().d[0] = 0;
        return r.exec(exec_lvo::OpenLibrary) == ExitReason::Halt ? r.cpu().d[0] : 0;
    }
    const u32 io = kData + 0x700;
    LibraryCall args;
    args.a[0] = name;
    args.a[1] = io;
    if (!by_code) {
        u32 d0 = 0;
        (void)g_exec.call_library(g_exec.exec_base(), exec_lvo::OpenDevice, args, d0);
    } else {
        r.cpu().a[0] = name;
        r.cpu().a[1] = io;
        r.cpu().d[0] = 0;
        r.cpu().d[1] = 0;
        (void)r.exec(exec_lvo::OpenDevice);
    }
    return r.get32(io + io_Device);
}

// A task that waits for another's load gives up when its run ends, and goes on
// waiting through an exit that is only left over. The loader, on a processor of
// its own, needs the lock to finish, so a waiter must not hold it meanwhile.
void a_wait_for_a_load_ends_with_the_waiters_run(Opened what, Comes comes) {
    CoresRig m;
    Rig& r = m.r;
    m.cores.now_us = 1;  // 0 is no clock
    SlowLoad slow;
    g_exec.set_segment_loader(what == Opened::Device ? SegmentLoader{load_slow_device, &slow}
                                                     : SegmentLoader{});
    if (what == Opened::Library) {
        CHECK(g_exec.add_library_provider(LibraryProvider{"slow.library", kHombreLibVersion,
                                                          make_slow_library, &slow}));
    } else if (what == Opened::Class) {
        CHECK(slow.classes.make(r.m, g_exec, "slow.datatype", "slow.datatype 1.0",
                                make_slow_class, &slow) != 0);
    }
    const bool by_code = comes == Comes::Break || comes == Comes::End;
    bool loaded = false;
    Body loader_body = [&] {
        CHECK(m.cores.go(1));  // processor 1 takes the boot task
        (void)open_slow(r, what, false);
        loaded = true;
    };
    u32 got = 0;
    bool gave_back = false;
    Body waiter_body = [&] {
        if (comes == Comes::LeftoverExit) {
            r.cpu().exit = ExitReason::Break;
        }
        got = open_slow(r, what, by_code);
        gave_back = true;
    };
    m.cores.input = true;
    const u32 loader = start_native(r, "loader", loader_body);
    CHECK(g_exec.yield_in_native());
    CHECK(m.cores.go(0));  // the loader waits on processor 0
    CHECK(m.cores.halted[0]);
    CHECK_EQ(slow.loads, 1u);
    const u32 waiter = start_native(r, "waiter", waiter_body);
    std::signal(SIGALRM, stuck);
    alarm(20);
    CHECK(g_exec.yield_in_native());  // it finds the load under way
    CHECK(!gave_back);
    if (comes == Comes::End) {
        g_exec.request_rescue(Rescue::End, static_cast<u32>(slot_of(waiter)), waiter);
        g_exec.run_rescue();
    } else if (comes != Comes::LeftoverExit) {
        g_exec.signal_task(waiter, SIGBREAKF_CTRL_C);
    }
    const auto finish_load = [&] {
        g_exec.signal_task(loader, kFinishLoad);
        CHECK(m.cores.go(0));
        CHECK(loaded);
    };
    m.cores.now_us += 2000;
    CHECK(g_exec.yield_in_native());
    if (comes == Comes::LeftoverExit) {
        CHECK(!gave_back);
        finish_load();
        m.cores.now_us += 2000;
        CHECK(g_exec.yield_in_native());
    }
    CHECK(gave_back);
    CHECK_EQ(got != 0, comes == Comes::LeftoverExit);
    if (comes != Comes::LeftoverExit) {
        CHECK(!loaded);
        finish_load();
    }
    alarm(0);
    CHECK_EQ(slow.loads, 1u);
    CHECK(r.walk(r.base() + TaskWait).empty());
    CHECK(m.cores.lock.held_by(t_core));
    g_exec.set_segment_loader(SegmentLoader{});
}

// More processors than a word of a set has bits each run a task of their own.
// A Forbid lists them all, one still at work keeps the first processor's tick
// normal, and a wake kicks a single one of them.
void a_task_runs_on_each_of_many_processors() {
    CoresRig m(kMaxProcessors);
    Rig& r = m.r;
    m.cores.input = true;
    m.cores.now_us = 1;
    m.cores.may_slow = [](bool all_idle) { return all_idle; };
    std::vector<u32> tasks(kMaxProcessors);
    std::vector<u32> ran_on(kMaxProcessors, ~0u);
    std::vector<u32> ended(kMaxProcessors);
    std::vector<Body> bodies(kMaxProcessors);
    for (u32 i = 1; i < kMaxProcessors; ++i) {
        bodies[i] = [&, i] {
            NativeWait wait;
            CHECK(g_exec.wait_native(0x10000, ~u64(0), wait));
            ran_on[i] = t_core;
            CHECK(m.cores.go(0));
            CHECK(g_exec.wait_native(0x20000, ~u64(0), wait));
            ended[i] = 1;
        };
        tasks[i] = start_native(r, i == kMaxProcessors - 1 ? "last" : "each", bodies[i]);
    }
    CHECK(g_exec.yield_in_native());  // each starts here, and waits
    for (u32 i = 1; i < kMaxProcessors; ++i) {
        CHECK_EQ(slot(slot_of(tasks[i])).state, TaskState::Waiting);
        g_exec.signal_task(tasks[i], 0x10000);
        CHECK(m.cores.go(i));
        CHECK_EQ(ran_on[i], i);
    }
    TaskInfo info;
    for (u32 i = 1; i < kMaxProcessors; ++i) {
        CHECK_EQ(g_exec.scheduler().running_on(i), slot_of(tasks[i]));
        CHECK(g_exec.task_info(static_cast<u32>(slot_of(tasks[i])), info));
        CHECK_EQ(info.core, static_cast<i32>(i));
    }
    CHECK_EQ(find_named(r, "last"), tasks[kMaxProcessors - 1]);
    for (const bool listed : {true, false, true, false}) {
        from_cpp(listed ? exec_lvo::Forbid : exec_lvo::Permit);
        for (u32 i = 1; i < kMaxProcessors; ++i) {
            CHECK_EQ(times_listed(r, TaskReady, tasks[i]), listed ? 1u : 0u);
        }
    }

    // One after another they halt.
    const auto all_idle = [&] {
        m.cores.before_halt = [&] { m.cores.interrupted = true; };
        CHECK(g_exec.idle_unlocked());
        return m.cores.last_all_idle;
    };
    for (u32 i = 1; i < kMaxProcessors; ++i) {
        CHECK(!all_idle());
        CHECK(m.cores.go(i));
        CHECK(m.cores.halted[i]);
    }
    CHECK(all_idle());
    m.cores.kicks.clear();
    for (u32 i = 1; i < kMaxProcessors; ++i) {
        g_exec.signal_task(tasks[i], 0x20000);
        CHECK_EQ(m.cores.kicks.size(), i);
        CHECK_EQ(m.cores.kicks_of(i), 1u);
    }
    for (u32 i = 1; i < kMaxProcessors; ++i) {
        CHECK(m.cores.go(i));
    }
    CHECK_EQ(std::count(ended.begin(), ended.end(), 1u), kMaxProcessors - 1);
    CHECK_EQ(g_exec.scheduler().active_count(), 1u);
}

void processors_without_memory_are_no_host() {
    CoresRig m;
    TaskHost many = m.cores.host();
    many.core_count = [](void*) { return 100000u; };
    g_exec.set_task_host(many);
    {
        const FailingMemory none(0);
        CHECK(!g_exec.init(m.r.m, kFreeStart, kTestChipEnd, kTestGuestBytes));
    }
    CHECK(logged("exec: no memory for the task table"));
}


}  // namespace

int main() {
    a_sleep_with_an_exit_set_changes_nothing();
    for (const Opened what : {Opened::Library, Opened::Device, Opened::Class}) {
        for (const Comes comes :
             {Comes::Break, Comes::End, Comes::BreakOutsideCode, Comes::LeftoverExit}) {
            a_wait_for_a_load_ends_with_the_waiters_run(what, comes);
        }
    }
    a_yield_lets_a_waiting_processor_in();
    a_wait_for_the_lock_halts_after_a_short_look();
    a_processor_a_release_names_looks_again();
    a_wait_behind_an_owner_halts_at_once();
    a_release_before_the_halt_for_the_lock_is_not_lost();
    a_processor_that_waited_long_has_the_lock_next();
    the_owner_waits_for_no_processor_that_waited_long();
    a_yield_lets_a_processor_halted_for_the_lock_in();
    a_kick_during_a_halt_for_the_lock_is_not_lost();
    a_task_removed_while_its_processor_waits_for_the_lock_goes();
    queued_rescue_requests_are_all_carried_out();
    init_leaves_the_first_processor_the_lock();
    each_processor_keeps_its_tasks_state();
    forbid_and_disable_keep_the_other_processors_out();
    inline_nest_counts_take_effect_at_once();
    forbid_called_from_c_plus_plus_takes_effect_at_once();
    a_switch_to_another_task_gives_forbid_up();
    a_task_that_ends_under_forbid_lets_the_others_in();
    a_wait_after_an_inline_forbid_lets_the_others_in();
    a_software_interrupt_queued_under_disable_runs_while_its_task_waits();
    a_wake_at_the_frame_still_runs_the_vertical_blank_servers();
    an_end_of_a_forbidding_task_lets_the_others_in();
    chains_keep_the_lock_where_no_other_processor_may_come_in();
    forbid_pauses_the_processors_in_translated_code(false);
    forbid_pauses_the_processors_in_translated_code(true);
    a_forbidding_task_moves_to_an_idle_processor(exec_lvo::Forbid, exec_lvo::Permit);
    a_forbidding_task_moves_to_an_idle_processor(exec_lvo::Disable, exec_lvo::Enable);
    a_forbidding_task_moves_before_a_sleeper_wakes(true);
    a_forbidding_task_moves_before_a_sleeper_wakes(false);
    idle_processors_wake_for_the_tasks_they_may_take();
    a_task_an_idle_processor_stands_on_wakes_there();
    a_kick_before_the_halt_ends_it();
    a_wake_from_the_idle_poll_needs_no_halt();
    let_run_takes_no_task_below_one_running_elsewhere();
    a_task_running_elsewhere_keeps_every_task_from_waiting();
    a_ready_task_of_another_processor_keeps_every_task_from_waiting();
    every_task_waiting_ends_the_boot_tasks_wait_where_it_halts();
    a_processor_with_nothing_to_take_parks_its_task();
    a_new_task_starts_on_its_creators_processor();
    an_end_stops_code_running_on_another_processor(false);
    an_end_stops_code_running_on_another_processor(true);
    an_end_of_a_waiting_task_is_carried_out_where_it_halts();
    an_end_of_a_program_task_on_another_processor_removes_it();
    for (const BlockedIn in : {BlockedIn::Wait, BlockedIn::Semaphore, BlockedIn::Sleep}) {
        a_waiting_task_removed_from_another_processor_never_returns(in, false);
        a_waiting_task_removed_from_another_processor_never_returns(in, true);
    }
    a_removed_native_task_starts_no_run();
    a_removed_native_task_takes_no_semaphore();
    a_removed_tasks_stack_and_memory_go_at_once();
    a_processor_polls_on_a_stack_of_its_own();
    every_task_waiting_is_found_from_a_processors_own_stack();
    a_suspended_task_removed_from_another_processor_runs_no_further();
    stop_code_of_ends_code_on_another_processor();
    rem_task_of_a_task_on_another_processor_waits_for_it_to_leave();
    a_suspended_task_on_another_processor_waits_to_be_resumed();
    a_task_suspended_in_a_patch_run_keeps_the_others_out();
    a_task_suspended_while_it_waits_in_a_patch_run_keeps_no_one_out();
    tasks_running_elsewhere_are_found_and_listed_under_forbid(false);
    tasks_running_elsewhere_are_found_and_listed_under_forbid(true);
    ending_children_on_other_processors_pauses_them_first();
    ending_children_leaves_the_boot_task_to_its_processor();
    library_open_close_expunge_and_init_run_as_under_forbid();
    an_open_keeps_its_forbid_to_itself();
    no_processor_polls_during_a_forbid();
    idle_unlocked_drops_the_lock_around_the_halt();
    idle_unlocked_expires_the_timers();
    a_halt_until_a_kick_has_a_slow_tick();
    the_first_processor_slows_with_every_processor_idle();
    the_first_processor_keeps_its_tick_while_another_works();
    the_first_processor_keeps_its_tick_when_the_host_says_so();
    a_kick_as_the_tick_slows_leaves_it_normal();
    a_slow_halt_with_no_input_to_come_ends_at_an_interrupt();
    an_idle_processor_stays_halted_until_kicked();
    an_idle_owner_looks_around_at_every_interrupt();
    a_held_processor_looks_around_at_every_interrupt();
    a_held_processor_is_not_kicked_for_a_task_it_cannot_take();
    a_task_suspended_by_a_yields_poll_waits_to_be_resumed();
    a_quiet_wait_ends_with_its_signals_or_its_time();
    a_native_wait_ends_when_woken_or_signalled();
    a_wake_before_a_native_wait_is_kept();
    an_end_wakes_a_boot_task_that_waits_quietly();
    a_sleep_ends_when_any_processor_finds_it_over();
    a_semaphore_passes_between_processors();
    a_request_made_while_one_is_carried_out_is_kept();
    a_newer_request_replaces_one_left_for_another_processor();
    a_processor_that_stays_in_translated_code_is_reported();
    for (u32 late = 0; late < static_cast<u32>(Late::Count); ++late) {
        a_removed_native_task_writes_nothing(static_cast<Late>(late));
    }
    a_task_that_removes_itself_is_cleaned_up_in_full();
    an_end_carried_out_on_a_removed_tasks_stack_is_done_in_full();
    for (const RunBy by :
         {RunBy::RunCommandIn, RunBy::RunCommandFromCpp, RunBy::RunCommandFromCode}) {
        a_removed_shell_leaves_dos_after_its_command(by);
    }
    a_forbid_waits_for_a_task_writing_the_dos_list(false);
    a_forbid_waits_for_a_task_writing_the_dos_list(true);
    a_forbid_halts_again_after_a_tick_until_the_writer_lets_go();
    for (const Holds holds :
         {Holds::ListShared, Holds::ListWriteWaiting, Holds::OtherLock, Holds::ListWriteNoGate}) {
        a_forbid_goes_ahead_at_once_past(holds);
    }
    a_forbid_gives_up_on_a_writer_that_holds_on();
    a_forbid_counts_only_its_wait_with_the_lock_free();
    a_forbid_waits_for_a_writer_given_up_on_only_after_it_let_go();
    the_dos_list_waits_for_a_forbid_and_for_no_other_lock(false);
    the_dos_list_waits_for_a_forbid_and_for_no_other_lock(true);
    a_forbid_in_a_closed_run_keeps_the_lock(false);
    a_forbid_in_a_closed_run_keeps_the_lock(true);
    a_command_run_by_a_native_is_preempted<OneProcessor>();
    a_command_run_by_a_native_is_preempted<Processors>();
    another_processor_comes_in_while_a_command_computes();
    a_forbid_over_a_command_keeps_the_others_out();
    an_end_reaches_a_preempted_command<OneProcessor>();
    an_end_reaches_a_preempted_command<Processors>();
    an_end_reaches_a_command_computing_elsewhere();
    an_end_reaches_a_command_that_keeps_the_lock(0);
    an_end_reaches_a_command_that_keeps_the_lock(1);
    ctrl_c_reaches_a_command_run_by_a_native<OneProcessor>();
    ctrl_c_reaches_a_command_run_by_a_native<Processors>();
    commands_run_by_natives_move_between_processors();
    for (const Stands on : {Stands::Waiting, Stands::Suspended, Stands::Own}) {
        for (const bool inline_forbid : {false, true}) {
            for (const bool expiry : {false, true}) {
                a_polls_forbid_keeps_the_other_processors_out(on, inline_forbid, expiry);
            }
        }
    }
    a_polls_forbid_keeps_the_other_processors_out(Stands::Waiting, false, false, true);
    a_polls_forbid_keeps_the_other_processors_out(Stands::Waiting, true, true, true);
    a_forbid_a_poll_leaves_ends_with_it();
    a_poll_that_waits_under_its_forbid_lets_the_others_in();
    one_core_moves_the_tasks_to_the_first_processor();
    with_one_core_a_dos_list_writer_keeps_its_processor();
    for (const bool inline_forbid : {false, true}) {
        with_one_core_a_forbid_hands_the_processor_to_a_preempted_writer(inline_forbid);
        with_one_core_a_forbid_hands_the_processor_to_a_writer_that_moved(inline_forbid);
    }
    a_halted_processor_past_the_limit_leaves_its_task();
    a_processor_past_the_limit_moves_once_its_task_lets_the_others_in(exec_lvo::Forbid,
                                                                      exec_lvo::Permit);
    a_processor_past_the_limit_moves_once_its_task_lets_the_others_in(exec_lvo::Disable,
                                                                      exec_lvo::Enable);
    a_patch_run_on_a_processor_past_the_limit_ends_before_it_moves();
    a_yield_on_a_processor_past_the_limit_leaves_it();
    for (const bool while_halted : {false, true}) {
        a_key_wait_leaves_a_processor_past_the_limit(while_halted);
    }
    for (const bool suspended : {false, true}) {
        a_wait_leaves_a_processor_past_the_limit(suspended);
    }
    task_info_names_the_processor_of_a_task();
    a_task_runs_on_each_of_many_processors();
    processors_without_memory_are_no_host();
    tasks_run_on_processors_in_parallel(4);
    tasks_run_on_processors_in_parallel(70);
    processors_come_and_go_while_tasks_run();
    tasks_wake_each_other_across_processors();
    each_task_keeps_its_floating_point_unit();
    return check::finish("test_exec_cores");
}
