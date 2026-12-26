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

#include "task_cores.hpp"

#include "../common/idle_pace.hpp"
#include "../common/per_core.hpp"
#include "../common/serial.hpp"
#include "apic.hpp"
#include "clock.hpp"
#include "amiga/run.hpp"
#include "monitor.hpp"
#include "panic.hpp"
#include "percpu.hpp"
#include "smp.hpp"
#include "tlb.hpp"
#include "usb_keyboard.hpp"
#include "watchdog.hpp"

namespace hombre {

namespace {

// The number of an online processor that runs no tasks.
constexpr u32 kNoCore = ~u32{0};

constinit LibraryLock<> library_lock;
constinit u32 core_count = 1;
// The CPU each processor is, and its APIC id.
constinit PerCore<u32> cpu_of;
constinit PerCore<u32> apic_of;
constinit TaskStacks* core_stacks = nullptr;
// Set once the processors are numbered.
constinit bool numbered = false;
// Lock waits that found interrupts off: the halt would turn them on, so
// they look on instead.
constinit u32 parks_with_irqs_off = 0;

// The turn is odd while the processor writes its sample.
struct alignas(64) TickRecord {
    u32 turn = 0;
    CoreSample sample{};
};

constinit PerCore<TickRecord> ticks;
constinit PerCore<u64> halted_us;

u32 core_number(void*) {
    return this_cpu().core;
}

u32 counted_cores(void*) {
    return core_count;
}

void kick(void*, u32 core) {
    smp_wake(cpu_of[core]);
}

// Halts until the next interrupt, with interrupts on afterwards, unless due
// says there is nothing to wait for. Interrupts come on only as the processor
// halts, so a wake sent after that look ends the halt.
template <typename Due>
void halt_while(Due due) {
    PerCpu& cpu = this_cpu();
    irq_disable();
    if (due()) {
        cpu.halted = true;
        asm volatile("sti; hlt" : : : "memory");
        cpu.halted = false;
    } else {
        irq_enable();
    }
}

// One turn of a wait for the lock: a shootdown sent by the holder is
// answered here, since the waiter may have interrupts off.
void relax(void*) {
    tlb_answer();
    asm volatile("pause" : : : "memory");
}

bool halt(void*, const u32* kicks, u32 seen) {
    if ((irq_save() & kRflagsInterrupt) == 0) {
        relax(nullptr);
        return usb_keyboard_possible();
    }
    halt_while([&] { return __atomic_load_n(kicks, __ATOMIC_ACQUIRE) == seen; });
    return usb_keyboard_possible();
}

void slow_tick(void*, bool slow) {
    // A halt starts the slow tick's period anew, and one that keeps ending
    // sooner lets none come: going to sleep and waking count as beats.
    watchdog_alive();
    // The meter hears of slow ticks from before they start until after they
    // end. The boot processor keeps a rate the devices it polls can live
    // with; a halted one that only a kick is to end needs no tick.
    if (slow) {
        monitor_core_slowed(true);
        if (this_cpu().cpu_id == 0) {
            apic_slow_timer_to(kApicIdleTimerHz);
        } else {
            apic_slow_timer();
        }
    } else {
        apic_resume_timer();
        monitor_core_slowed(false);
    }
}

void serialize(void*) {
    u32 eax = 0;
    u32 ebx = 0;
    u32 ecx = 0;
    u32 edx = 0;
    asm volatile("cpuid" : "+a"(eax), "=b"(ebx), "+c"(ecx), "=d"(edx) : : "memory");
}

void no_answer(void*, const CoreSet& cores) {
    panic_begin();
    serial::write("m68k: no answer from cpu");
    cores.for_each([](u32 core) {
        serial::write(" ");
        serial::write_dec(cpu_of[core]);
    });
    serial::write("\n");
    panic();
}

// A halt would turn interrupts on, so one that waits with them off looks on.
void park(void*, u32 core) {
    if ((irq_save() & kRflagsInterrupt) == 0) {
        if (__atomic_fetch_add(&parks_with_irqs_off, 1, __ATOMIC_RELAXED) == 0) {
            serial::write("smp: lock wait with interrupts off from 0x");
            serial::write_hex(reinterpret_cast<u64>(__builtin_return_address(0)));
            serial::write("\n");
        }
        relax(nullptr);
        return;
    }
    halt_while([core] { return library_lock.noted(core); });
}

// The timer's interrupt may come this much late; a beam wait closer than that
// to its end spins instead.
constexpr u64 kIdleWakeMarginUs = 250;

// The look comes with interrupts off. The boot processor showing the chip set
// display halts only until its next interrupt (the tick, an IPI or a device
// interrupt), never a one-shot, and its beam wait closer than the next tick
// plus kIdleWakeMarginUs spins; the tick runs the copper and draws, so a halt
// never delays them. Elsewhere a wait with an end is woken by its own timer
// interrupt kIdleWakeMarginUs before that end, or by the tick if that comes
// sooner; within the margin it spins. A wait without an end halts to the next
// interrupt while the timer runs at its normal rate. An event posted after the
// look comes with a wake, which ends the halt too.
bool idle_halt(void*, const u32* events, u32 wanted, u64 until_us, const void*) {
    if ((irq_save() & kRflagsInterrupt) == 0) {
        return false;
    }
    u64 to_tick = 0;
    const bool tick_known = apic_us_to_tick(to_tick);
    const IdleHaltPlan plan = boot_halt_plan(this_cpu().cpu_id == 0 && m68k_display_taken(),
                                             clock_us(), until_us, to_tick, tick_known,
                                             kIdleWakeMarginUs);
    if (plan == IdleHaltPlan::Spin) {
        irq_enable();
        return false;
    }
    bool halted = false;
    const u64 halt_from_us = clock_us();
    halt_while([&] {
        if ((__atomic_load_n(events, __ATOMIC_SEQ_CST) & wanted) != 0) {
            return false;
        }
        if (plan == IdleHaltPlan::HaltToInterrupt) {
            halted = true;
            return true;
        }
        const u64 now = clock_us();
        if (now + kIdleWakeMarginUs >= until_us) {
            return false;
        }
        halted = apic_wake_within_us(until_us - kIdleWakeMarginUs - now);
        return halted;
    });
    if (halted) {
        const u64 now = clock_us();
        __atomic_fetch_add(&halted_us[this_cpu().core], now - halt_from_us, __ATOMIC_RELAXED);
        if (plan == IdleHaltPlan::HaltOneShot && now > until_us) {
            m68k_beam_wake_late(now - until_us);
        }
    }
    return halted;
}

// Halts a paced processor until about until_us, or until an event it waits
// for or any interrupt. Where the boot processor shows the chip set display
// it halts only to its next tick, and only when the tick is not past until_us;
// elsewhere a one-shot wakes it, and waking late only gives the task credit.
bool pace_halt(void*, const u32* events, u32 wanted, u64 until_us) {
    if ((irq_save() & kRflagsInterrupt) == 0) {
        return false;
    }
    u64 to_tick = 0;
    const bool tick_known = apic_us_to_tick(to_tick);
    const PaceHaltPlan plan = pace_halt_plan(this_cpu().cpu_id == 0 && m68k_display_taken(),
                                             clock_us(), until_us, to_tick, tick_known);
    if (plan == PaceHaltPlan::Refuse) {
        irq_enable();
        return false;
    }
    bool halted = false;
    const u64 halt_from_us = clock_us();
    halt_while([&] {
        if ((__atomic_load_n(events, __ATOMIC_SEQ_CST) & wanted) != 0) {
            return false;
        }
        if (plan == PaceHaltPlan::HaltToInterrupt) {
            halted = true;
            return true;
        }
        const u64 now = clock_us();
        if (now >= until_us) {
            return false;
        }
        halted = apic_wake_within_us(until_us - now);
        return halted;
    });
    if (halted) {
        const u64 now = clock_us();
        __atomic_fetch_add(&halted_us[this_cpu().core], now - halt_from_us, __ATOMIC_RELAXED);
    }
    return halted;
}

void idle_wake(void*, u32 core) {
    if (core < __atomic_load_n(&core_count, __ATOMIC_RELAXED)) {
        smp_wake(cpu_of[core]);
    }
}

u64 idle_now(void*) {
    return clock_us();
}

// What an application processor runs from its halt loop: it leaves that
// loop's stack, for good, for the one of its own among the task stacks.
void leave_for_own_stack(void*) {
    u64 unused = 0;
    task_switch(&unused, core_stacks->saved_rsp(kCoreContext + this_cpu().core));
}

}  // namespace

u32 task_cores_prepare(TaskStacks& stacks, void (*enter)(void*)) {
    core_stacks = &stacks;
    core_count = 1;
    const u32 cpus = smp_cpu_count();
    const bool room = cpu_of.reserve(cpus) && apic_of.reserve(cpus) && ticks.reserve(cpus) &&
                      halted_us.reserve(cpus);
    if (!room) {
        serial::write("smp: no memory to run tasks on more than one cpu\n");
    }
    cpu_of[0] = 0;
    apic_of[0] = this_cpu().apic_id;
    for (u32 cpu_id = 1; cpu_id < cpus; ++cpu_id) {
        PerCpu* cpu = smp_cpu(cpu_id);
        if (cpu == nullptr) {
            continue;
        }
        if (!room) {
            cpu->core = kNoCore;
            continue;
        }
        if (!stacks.create(kCoreContext + core_count, enter, nullptr)) {
            serial::write("smp: no stack for cpu ");
            serial::write_dec(cpu_id);
            serial::write("\n");
            cpu->core = kNoCore;
            continue;
        }
        cpu->core = core_count;
        cpu_of[core_count] = cpu_id;
        apic_of[core_count] = cpu->apic_id;
        ++core_count;
    }
    __atomic_store_n(&numbered, core_count > 1, __ATOMIC_RELEASE);
    return core_count;
}

void task_cores_host(TaskHost& host) {
    host.lock = &library_lock;
    host.core = core_number;
    host.core_count = counted_cores;
    host.kick = kick;
    host.halt = halt;
    host.serialize = serialize;
    host.relax = relax;
    host.slow_tick = slow_tick;
    host.park = park;
    host.no_answer = no_answer;
}

void task_cores_unlock() {
    const u32 next = library_lock.unlock();
    if (next != LibraryLock<>::kNobody) {
        kick(nullptr, next);
    }
}

void task_cores_start() {
    u32 sent = 1;
    for (u32 core = 1; core < core_count; ++core) {
        if (smp_start_call(cpu_of[core], &leave_for_own_stack, nullptr)) {
            ++sent;
        } else {
            serial::write("smp: cpu ");
            serial::write_dec(cpu_of[core]);
            serial::write(" does not answer\n");
        }
    }
    serial::write("smp: ");
    serial::write_dec(sent);
    serial::write(" cpus run tasks\n");
}

m68k::Jit::IdleHooks task_cores_idle_hooks() {
    return m68k::Jit::IdleHooks{&idle_halt, &idle_wake, &idle_now, nullptr, nullptr, &pace_halt};
}

LibraryLock<>& task_cores_lock() {
    return library_lock;
}

u32 task_cores_count() {
    return core_count;
}

u32 task_cores_parks_with_irqs_off() {
    return __atomic_load_n(&parks_with_irqs_off, __ATOMIC_RELAXED);
}

u64 task_cores_halted_us(u32 core) {
    const u64* const us = halted_us.get(core);
    return us != nullptr ? __atomic_load_n(us, __ATOMIC_RELAXED) : 0;
}

// Until the processors are numbered, and where only one runs tasks, that one is
// the boot processor, number 0.
bool task_cores_self(u32& core) {
    const PerCpu& cpu = this_cpu();
    if (!__atomic_load_n(&numbered, __ATOMIC_ACQUIRE)) {
        core = 0;
        return cpu.cpu_id == 0;
    }
    core = cpu.core;
    return core < core_count;
}

bool task_cores_include(u32 apic_id) {
    for (u32 core = 0; core < core_count; ++core) {
        if (apic_of[core] == apic_id) {
            return true;
        }
    }
    return false;
}

void task_cores_tick(const TrapFrame& frame, bool slice_end, m68k::Jit& jit) {
    u32 core = 0;
    if (!task_cores_self(core)) {
        return;
    }
    TickRecord& record = ticks[core];
    __atomic_store_n(&record.turn, record.turn + 1, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    record.sample = {frame.rip, frame.rsp, frame.rflags, frame.r15};
    __atomic_store_n(&record.turn, record.turn + 1, __ATOMIC_RELEASE);
    if (slice_end) {
        jit.request_resched(core);
    }
}

bool task_cores_sample(u32 core, CoreSample& out) {
    if (core >= core_count) {
        return false;
    }
    const TickRecord& record = ticks[core];
    // A few tries do: the processor writes once a millisecond.
    for (u32 attempt = 0; attempt < 8; ++attempt) {
        const u32 turn = __atomic_load_n(&record.turn, __ATOMIC_ACQUIRE);
        if (turn == 0 || (turn & 1) != 0) {
            continue;
        }
        out = record.sample;
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&record.turn, __ATOMIC_RELAXED) == turn) {
            return true;
        }
    }
    return false;
}


}
