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

#include "failsafe.hpp"

#include "../common/format.hpp"
#include "../common/monitor_snapshot.hpp"
#include "../common/serial.hpp"
#include "apic.hpp"
#include "boot_framebuffer.hpp"
#include "boot_log.hpp"
#include "clock.hpp"
#include "devlink.hpp"
#include "gdt.hpp"
#include "hda.hpp"
#include "m68k_run.hpp"
#include "monitor.hpp"
#include "net.hpp"
#include "panic.hpp"
#include "percpu.hpp"
#include "smp.hpp"

#include <new>

extern "C" [[noreturn]] void failsafe_main();

namespace hombre {

namespace {

constexpr u32 kNobody = ~u32{0};
// The stack what remains runs on: the one the failure happened on may be the
// one that overflowed, an interrupt's, or a task's that is gone.
constexpr u64 kStackBytes = 64 * 1024;
// How long the boot CPU waits for another one to have written its report,
// and how long that one waits for the boot CPU to take the machine over.
constexpr u64 kReportWaitUs = 2000000;
constexpr u64 kClaimWaitUs = 1000000;
// The time between two rounds while no timer runs.
constexpr u64 kRoundUs = 1000;
// A part that runs this long is taken to hang, and is cut short.
constexpr u64 kPartLimitUs = 2000000;
// After this many faults of its own the machine stops for good.
constexpr u32 kMostFaults = 8;
constexpr u64 kNmiVector = 2;
constexpr u64 kBreakpointVector = 3;
constexpr u64 kPageFaultVector = 14;
constexpr u64 kRflagsReserved = 0x2;

// The parts of the work, each turned off for good once it faults or hangs.
enum Part : u32 { kNoPart, kTask, kUsb, kKeys, kMonitor, kLog, kNetwork, kPartCount };

constexpr const char* kPartNames[kPartCount] = {
    "the loop", "the task lookup", "the USB pump", "the PS/2 keyboard",
    "the monitor", "the boot log", "the network",
};

alignas(16) constinit u8 stack[kStackBytes]{};
constinit const BootInfo* boot_info = nullptr;
// The CPU that runs what remains, kNobody until one does.
constinit u32 owner = kNobody;
// The failure and its account are written.
constinit bool reported = false;
constinit bool active = false;
constinit bool ticking = false;
constinit Failure failure{};
constinit char reason[MonitorSnapshot::kFailureColumns]{};
constinit char lines[MonitorSnapshot::kFailureLines][MonitorSnapshot::kFailureColumns]{};
constinit u32 line_count = 0;
constinit bool part_off[kPartCount]{};
constinit u32 part = kNoPart;
constinit u64 part_since_us = 0;
constinit u32 faults = 0;
constinit bool task_looked_up = false;

[[noreturn]] void park() {
    for (;;) {
        asm volatile("cli; hlt");
    }
}

// Writes one line of the account, cut where it does not fit.
class Line {
public:
    explicit Line(char (&text)[MonitorSnapshot::kFailureColumns]) : text_(text) { text_[0] = '\0'; }

    Line& add(const char* s) {
        for (; s != nullptr && *s != '\0'; ++s) {
            put(*s);
        }
        return *this;
    }

    Line& dec(u64 value) { return number(value, 10, 0); }

    Line& hex(u64 value, u32 width) { return number(value, 16, width); }

    // The text with its first letter in upper case.
    Line& capitalised(const char* s) {
        if (s != nullptr && *s >= 'a' && *s <= 'z') {
            put(static_cast<char>(*s - 'a' + 'A'));
            ++s;
        }
        return add(s);
    }

private:
    void put(char c) {
        if (length_ + 1 < MonitorSnapshot::kFailureColumns) {
            text_[length_++] = c;
            text_[length_] = '\0';
        }
    }

    Line& number(u64 value, unsigned base, u32 width) {
        char digits[24];
        const usize count = format_u64(digits, sizeof digits, value, base);
        for (usize i = count; i < width; ++i) {
            put('0');
        }
        return add(digits);
    }

    char (&text_)[MonitorSnapshot::kFailureColumns];
    u32 length_ = 0;
};

Line next_line() {
    const u32 at = line_count < MonitorSnapshot::kFailureLines ? line_count++
                                                               : MonitorSnapshot::kFailureLines - 1;
    return Line(lines[at]);
}

// What failed, where, and why, as far as it is known.
void compose() {
    line_count = 0;
    Line first = next_line();
    switch (failure.kind) {
    case FailureKind::Exception:
        if (failure.vector < kExceptionCount) {
            const ExceptionInfo info = exception_info(static_cast<u8>(failure.vector));
            first.capitalised(info.name).add(" (").add(info.mnemonic).add(")");
        } else {
            first.add("Unexpected interrupt ").dec(failure.vector);
        }
        break;
    case FailureKind::Panic:
        first.add("Kernel panic");
        break;
    case FailureKind::Hang:
        first.add("Hung with interrupts off for ").dec(failure.hung_ms).add(" ms");
        break;
    case FailureKind::Stopped:
        first.add("The boot stopped");
        break;
    }
    first.add(" on cpu ").dec(failure.cpu);
    if (failure.has_rip) {
        Line where = next_line();
        where.add("rip ").hex(failure.rip, 16);
        if (failure.kind == FailureKind::Exception && failure.vector == kPageFaultVector) {
            where.add("  address ").hex(failure.address, 16);
        }
        if (failure.kind == FailureKind::Exception && failure.vector < kExceptionCount &&
            exception_has_error_code(static_cast<u8>(failure.vector))) {
            where.add("  error ").hex(failure.error, 1);
        }
    }
    if (reason[0] != '\0' &&
        (failure.kind == FailureKind::Panic || failure.kind == FailureKind::Stopped)) {
        next_line().add(reason);
    }
}

// The task the failing CPU ran, once: exec's tables may be what failed.
void add_task_line() {
    char name[32];
    if (!m68k_task_of_cpu(failure.cpu, name)) {
        return;
    }
    if (line_count < MonitorSnapshot::kFailureLines) {
        next_line().add("Task: ").add(name);
    }
    serial::write("failsafe: cpu ");
    serial::write_dec(failure.cpu);
    serial::write(" ran task ");
    serial::write(name);
    serial::write("\n");
}

// The monitor's host: no task runs, nothing is read under a lock, and
// nothing that writes a disk or needs a task is offered.
bool current_task(u32, i32& slot, u32& task_addr) {
    slot = -1;
    task_addr = 0;
    return false;
}

LockEntry enter() {
    return LockEntry::Taken;
}

bool take_screen(Framebuffer& out) {
    if (boot_info == nullptr || boot_info->fb.phys == 0) {
        return false;
    }
    out = make_framebuffer(*boot_info);
    return true;
}

void give_screen() {
    boot_log::show();
}

void refresh_screen() {}

u32 polls() {
    return 0;
}

void snapshot(MonitorSnapshot& out) {
    new (&out) MonitorSnapshot{};
    out.task_cores = 1;
    out.one_core = true;
    for (u32 i = 0; i < line_count; ++i) {
        __builtin_memcpy(out.failure[i], lines[i], sizeof lines[i]);
    }
    out.failure_lines = line_count;
    constexpr char kStatus[] = "Stopped: R reboots, Esc shows the log";
    __builtin_memcpy(out.status, kStatus, sizeof kStatus);
    if (!part_off[kNetwork]) {
        net_snapshot(out.network);
    }
}

void tasks(MonitorSnapshot& out) {
    out.task_count = 0;
    out.tasks_total = 0;
}

MonitorHost host() {
    MonitorHost host{};
    host.current_task = &current_task;
    host.enter = &enter;
    host.take_screen = &take_screen;
    host.give_screen = &give_screen;
    host.refresh_screen = &refresh_screen;
    host.polls = &polls;
    host.snapshot = &snapshot;
    host.tasks = &tasks;
    return host;
}

void network_round() {
    net_tick();
    devlink_failsafe_poll();
    devlink_restart_tick();
}

void run_part(Part which, void (*work)()) {
    if (part_off[which]) {
        return;
    }
    part_since_us = clock_us();
    __atomic_store_n(&part, which, __ATOMIC_SEQ_CST);
    work();
    __atomic_store_n(&part, static_cast<u32>(kNoPart), __ATOMIC_SEQ_CST);
}

// Waits for the next round: for the timer's next interrupt, or without one
// by the clock.
void wait_round() {
    if (ticking) {
        asm volatile("sti; hlt" : : : "memory");
        return;
    }
    const u64 until = clock_us() + kRoundUs;
    while (clock_us() < until) {
        asm volatile("pause");
    }
}

// The part that faulted or hung is left out from now on, and the rounds
// start again on a stack of their own.
void part_failed(const char* what, u64 rip) {
    const u32 failed = __atomic_load_n(&part, __ATOMIC_SEQ_CST);
    __atomic_store_n(&part, static_cast<u32>(kNoPart), __ATOMIC_SEQ_CST);
    if (failed != kNoPart) {
        part_off[failed] = true;
    }
    ++faults;
    // It may have been writing a line itself.
    serial::take_over();
    serial::write("failsafe: ");
    serial::write(what);
    serial::write(" in ");
    serial::write(kPartNames[failed < kPartCount ? failed : kNoPart]);
    serial::write(" at rip 0x");
    serial::write_hex(rip);
    serial::write(failed != kNoPart ? ", left out from now on\n" : "\n");
    if (faults >= kMostFaults) {
        serial::write("failsafe: too many faults, the machine halts\n");
        park();
    }
}

// Has the trap return into a fresh round, with interrupts off.
void restart_from(TrapFrame& frame) {
    u64* top = reinterpret_cast<u64*>(stack + kStackBytes) - 1;
    *top = 0;
    frame.rip = reinterpret_cast<u64>(&failsafe_main);
    frame.cs = kKernelCodeSelector;
    frame.rflags = kRflagsReserved;
    frame.rsp = reinterpret_cast<u64>(top);
    frame.ss = kKernelDataSelector;
}

[[noreturn]] void enter_rounds() {
    const u64 top = reinterpret_cast<u64>(stack + kStackBytes);
    asm volatile("mov %0, %%rsp; xor %%ebp, %%ebp; call failsafe_main; ud2"
                 :
                 : "r"(top)
                 : "memory");
    __builtin_unreachable();
}

// The calling CPU owns the machine from here on, with interrupts off.
[[noreturn]] void run_machine() {
    // A failure early in the boot comes before the clock.
    if (clock_us() == 0) {
        clock_init();
    }
    ticking = apic_restart_timer();
    hda_silence();
    boot_log::hold();
    boot_log::show();
    monitor_failsafe_start(host());
    devlink_failsafe_start();
    const bool network_taken = net_failsafe_take();
    __atomic_store_n(&active, true, __ATOMIC_SEQ_CST);
    serial::write("failsafe: the system stopped: ");
    serial::write(lines[0]);
    serial::write("\n");
    for (u32 i = 1; i < line_count; ++i) {
        serial::write("failsafe: ");
        serial::write(lines[i]);
        serial::write("\n");
    }
    if (network_taken) {
        serial::write("failsafe: the network was in use as the system stopped\n");
    }
    serial::write(ticking ? "failsafe: F12 opens the monitor\n"
                          : "failsafe: F12 opens the monitor; no timer runs\n");
    enter_rounds();
}

}

void failsafe_init(const BootInfo& info) {
    boot_info = &info;
}

void failsafe_note_reason() {
    if (__atomic_load_n(&active, __ATOMIC_ACQUIRE)) {
        return;
    }
    const BootLogRing& ring = boot_log::log_ring();
    const BootLogRing::Lines last = ring.last_lines(1);
    u32 length = 0;
    for (u32 i = 0; i < last.length && length + 1 < sizeof reason; ++i) {
        const char c = ring.at(last.start + i);
        reason[length++] = c >= ' ' && c <= '~' ? c : ' ';
    }
    reason[length] = '\0';
}

[[noreturn]] void failsafe_enter(const Failure& what) {
    irq_disable();
    const u32 self = this_cpu().cpu_id;
    if (__atomic_load_n(&active, __ATOMIC_ACQUIRE) &&
        __atomic_load_n(&owner, __ATOMIC_ACQUIRE) == self) {
        // A panic in the work that remains.
        part_failed("a panic", 0);
        enter_rounds();
    }
    failure = what;
    compose();
    __atomic_store_n(&reported, true, __ATOMIC_RELEASE);
    // The boot CPU, which the NMI stopped, takes the machine over: it owns
    // the keyboards, the network and the monitor, and only it can start the
    // machine again without a reset.
    if (self != 0 && smp_cpu(0) != nullptr) {
        const LocalDeadline end = local_deadline_in_us(kClaimWaitUs);
        while (__atomic_load_n(&owner, __ATOMIC_ACQUIRE) == kNobody && !expired(end)) {
            asm volatile("pause");
        }
    }
    u32 expected = kNobody;
    if (!__atomic_compare_exchange_n(&owner, &expected, self, false, __ATOMIC_SEQ_CST,
                                     __ATOMIC_SEQ_CST) &&
        expected != self) {
        park();
    }
    if (self != 0) {
        serial::write("failsafe: cpu 0 does not answer, cpu ");
        serial::write_dec(self);
        serial::write(" takes over\n");
    }
    run_machine();
}

[[noreturn]] void failsafe_take_over() {
    irq_disable();
    const u32 self = this_cpu().cpu_id;
    const LocalDeadline end = local_deadline_in_us(kReportWaitUs);
    while (!__atomic_load_n(&reported, __ATOMIC_ACQUIRE) && !expired(end)) {
        asm volatile("pause");
    }
    u32 expected = kNobody;
    if (!__atomic_compare_exchange_n(&owner, &expected, self, false, __ATOMIC_SEQ_CST,
                                     __ATOMIC_SEQ_CST) &&
        expected != self) {
        park();
    }
    const u32 from = panic_reporter();
    if (!__atomic_load_n(&reported, __ATOMIC_ACQUIRE)) {
        failure = Failure{};
        failure.cpu = from;
        compose();
    }
    panic_adopt();
    serial::write("failsafe: cpu ");
    serial::write_dec(self);
    serial::write(" takes over from cpu ");
    serial::write_dec(from);
    serial::write("\n");
    run_machine();
}

bool failsafe_active() {
    return __atomic_load_n(&active, __ATOMIC_ACQUIRE);
}

bool failsafe_trap(TrapFrame& frame) {
    if (!__atomic_load_n(&active, __ATOMIC_RELAXED) ||
        this_cpu().cpu_id != __atomic_load_n(&owner, __ATOMIC_RELAXED)) {
        return false;
    }
    if (frame.vector >= kExceptionCount) {
        if (frame.vector != kApicSpuriousVector) {
            apic_eoi();
        }
        if (frame.vector == kApicTimerVector && part != kNoPart &&
            clock_us() - part_since_us >= kPartLimitUs) {
            part_failed("a hang", frame.rip);
            restart_from(frame);
        }
        return true;
    }
    // The stop of the others, or a watch that came late.
    if (frame.vector == kNmiVector) {
        return true;
    }
    if (frame.vector == kBreakpointVector) {
        return false;
    }
    part_failed(exception_info(static_cast<u8>(frame.vector)).mnemonic, frame.rip);
    restart_from(frame);
    return true;
}

}

// The rounds of what remains, until the machine is started again: the input
// first, so that F12 reaches the monitor in the same round.
extern "C" [[noreturn]] void failsafe_main() {
    using namespace hombre;
    if (ticking) {
        irq_enable();
    }
    for (;;) {
        if (!task_looked_up) {
            task_looked_up = true;
            run_part(kTask, &add_task_line);
        }
        run_part(kUsb, &monitor_failsafe_usb);
        run_part(kKeys, &monitor_failsafe_keys);
        run_part(kMonitor, &monitor_failsafe_tick);
        if (!monitor_window_open()) {
            run_part(kLog, &boot_log::turn_pages);
        }
        if (owner == 0) {
            run_part(kNetwork, &network_round);
        }
        wait_round();
    }
}
