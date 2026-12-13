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

#include "panic.hpp"

#include "../common/serial.hpp"
#include "apic.hpp"
#include "boot_log.hpp"
#include "clock.hpp"
#include "failsafe.hpp"
#include "hda.hpp"
#include "percpu.hpp"
#include "smp.hpp"

namespace hombre {

namespace {

constexpr u32 kNoCpu = ~u32{0};
constexpr u64 kStopWaitUs = 10000;

constinit u32 reporter = kNoCpu;
constinit u32 stopped = 0;

u32 stopped_count() {
    return __atomic_load_n(&stopped, __ATOMIC_ACQUIRE);
}

// Halts for good and leaves the registry of online CPUs as it is: a CPU that
// stops for a panic is counted by it.
[[noreturn]] void park() {
    for (;;) {
        asm volatile("cli; hlt");
    }
}

// Returns how many CPUs were sent the NMI.
u32 stop_others(u32 self) {
    u32 sent = 0;
    for (u32 cpu_id = 0; cpu_id < kMaxCpus; ++cpu_id) {
        const PerCpu* cpu = cpu_id == self ? nullptr : smp_cpu(cpu_id);
        if (cpu != nullptr) {
            apic_send_nmi(cpu->apic_id);
            ++sent;
        }
    }
    return sent;
}

}

[[noreturn]] void halt_cpu() {
    irq_disable();
    // Nobody fills the sound ring from here on.
    hda_silence();
    // With interrupts off it answers no shootdown from here on, so none must
    // wait for it.
    smp_take_offline();
    park();
}

void panic_begin() {
    irq_disable();
    const u32 self = this_cpu().cpu_id;
    u32 expected = kNoCpu;
    if (!__atomic_compare_exchange_n(&reporter, &expected, self, false, __ATOMIC_SEQ_CST,
                                     __ATOMIC_SEQ_CST)) {
        if (expected == self) {
            return;
        }
        // The boot CPU runs what remains of the machine; the reporting CPU's
        // NMI finds any other one here.
        if (self == 0) {
            failsafe_take_over();
        }
        park();
    }
    const u32 sent = stop_others(self);
    // With no other CPU there is nothing to wait for, and a failure early in
    // the boot has no clock to wait with.
    if (sent != 0) {
        const LocalDeadline end = local_deadline_in_us(kStopWaitUs);
        while (stopped_count() < sent && !expired(end)) {
            asm volatile("pause");
        }
    }
    serial::take_over();
}

[[noreturn]] void panic() {
    panic_with(Failure{});
}

[[noreturn]] void panic_with(Failure failure) {
    if (failsafe_report_entered(failure) > 1) {
        failsafe_report_failed(failure);
    }
    panic_report(failure);
}

[[noreturn]] void panic_report(Failure failure) {
    // Before the lines below: what the caller wrote last says why. A stop
    // notes it itself, before it says that it halts.
    if (failure.kind == FailureKind::Panic) {
        failsafe_note_reason();
    }
    panic_begin();
    hda_silence();
    // The other CPUs are stopped and the port taken over: the ring can be
    // replayed without a lock, and the lines below mirror into it. Shift
    // does not take it away again.
    boot_log::hold();
    boot_log::show();
    if (failure.kind != FailureKind::Stopped) {
        serial::write("panic: cpu ");
        serial::write_dec(this_cpu().cpu_id);
        serial::write("\n");
    }
    serial::write("smp: stopped ");
    serial::write_dec(stopped_count());
    serial::write(" cpus\n");
    // A hang may be told of by the processor that watched it.
    if (failure.kind != FailureKind::Hang) {
        failure.cpu = this_cpu().cpu_id;
    }
    failsafe_enter(failure);
}

bool panic_underway() {
    return __atomic_load_n(&reporter, __ATOMIC_ACQUIRE) != kNoCpu;
}

u32 panic_reporter() {
    const u32 cpu = __atomic_load_n(&reporter, __ATOMIC_ACQUIRE);
    return cpu == kNoCpu ? kMaxCpus : cpu;
}

void panic_adopt() {
    __atomic_store_n(&reporter, this_cpu().cpu_id, __ATOMIC_SEQ_CST);
}

void panic_nmi() {
    const u32 self = this_cpu().cpu_id;
    if (__atomic_load_n(&reporter, __ATOMIC_ACQUIRE) == self) {
        return;
    }
    __atomic_fetch_add(&stopped, 1u, __ATOMIC_RELEASE);
    if (self == 0) {
        failsafe_take_over();
    }
    park();
}

}
