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

#include "watchdog.hpp"

#include "../common/format.hpp"
#include "../common/hang_watch.hpp"
#include "../common/per_core.hpp"
#include "../common/serial.hpp"
#include "../common/watch_round.hpp"
#include "apic.hpp"
#include "clock.hpp"
#include "failsafe.hpp"
#include "nx.hpp"
#include "panic.hpp"
#include "percpu.hpp"
#include "smp.hpp"

namespace hombre {

namespace {

// An NMI that a processor has not taken after this long finds it hung for
// good, inside another NMI. No firmware holds one for so long, but the host of
// a virtual machine may: while it waits for a disk of its own, the processor
// stays in the instruction that wrote to a device.
constexpr u64 kAnswerUs = 500000;
constexpr u64 kHostedAnswerUs = 20000000;

struct Watch {
    HangWatch hang;
    // A stall was told of.
    bool stall_told;
    // Which processors its own ticks look at.
    WatchRound round;
};

constinit bool armed = false;
// One processor alone has none to watch it but its cycle counter.
constinit bool cycle_watch = false;
constinit u64 answer_us = kAnswerUs;
constinit HangWatch::Holds holds;
constinit PerCore<Watch> watches;

bool under_a_hypervisor() {
    constexpr u32 kHypervisorPresent = 1u << 31;
    u32 eax = 0;
    u32 ebx = 0;
    u32 ecx = 0;
    u32 edx = 0;
    nx::cpuid(1, eax, ebx, ecx, edx);
    return (ecx & kHypervisorPresent) != 0;
}

void write_hang(u32 cpu, u64 silent_us, u64 rip) {
    char line[96];
    u32 at = 0;
    const auto add = [&](const char* text) {
        while (*text != '\0' && at + 1 < sizeof line) {
            line[at++] = *text++;
        }
    };
    const auto number = [&](u64 value, unsigned base) {
        char digits[24];
        if (format_u64(digits, sizeof digits, value, base) != 0) {
            add(digits);
        }
    };
    add("watchdog: cpu ");
    number(cpu, 10);
    add(" has had interrupts off for ");
    number(silent_us / 1000, 10);
    add(" ms, at rip 0x");
    number(rip, 16);
    line[at] = '\0';
    // Dropped rather than waited for: the silent processor may hold the port.
    (void)serial::write_line_from_interrupt(line);
}

// The processor was held, which no code of its own can do: a stall of the
// machine under it (SMM, or a host that did not run it). Not a hang: its beat
// starts again from now. Told once per processor.
void stalled(Watch& watch, u32 cpu, u64 now, bool interrupts_on) {
    const u64 held_us = watch.hang.silent_us(now);
    watch.hang.beat(now);
    if (__atomic_load_n(&watch.stall_told, __ATOMIC_ACQUIRE)) {
        return;
    }
    char line[96];
    u32 at = 0;
    const auto add = [&](const char* text) {
        while (*text != '\0' && at + 1 < sizeof line) {
            line[at++] = *text++;
        }
    };
    char digits[24];
    add("watchdog: cpu ");
    if (format_u64(digits, sizeof digits, cpu, 10) != 0) {
        add(digits);
    }
    add(" was held for ");
    if (format_u64(digits, sizeof digits, held_us / 1000, 10) != 0) {
        add(digits);
    }
    add(interrupts_on ? " ms with interrupts on" : " ms with interrupts off");
    line[at] = '\0';
    // The next stall tells of itself when the port is taken, as it is when
    // the processor was held in a write to it.
    if (serial::write_line_from_interrupt(line)) {
        __atomic_store_n(&watch.stall_told, true, __ATOMIC_RELEASE);
    }
}

bool interrupts_were_on(const TrapFrame& frame) {
    constexpr u64 kRflagsInterrupt = 1ull << 9;
    return (frame.rflags & kRflagsInterrupt) != 0;
}

// Stops the machine for a processor that stays silent; called by the
// processor itself from the NMI, or by its watcher when it does not answer.
[[noreturn]] void stop_hung(u32 cpu, u64 rip, u64 silent_us, bool answered) {
    Failure failure;
    failure.kind = FailureKind::Hang;
    failure.cpu = cpu;
    failure.rip = rip;
    failure.has_rip = rip != 0;
    failure.hung_ms = silent_us / 1000;
    panic_begin();
    serial::write("watchdog: cpu ");
    serial::write_dec(cpu);
    serial::write(" hung with interrupts off for ");
    serial::write_dec(failure.hung_ms);
    serial::write(" ms");
    if (rip != 0) {
        serial::write(" at rip 0x");
        serial::write_hex(rip);
    }
    serial::write(answered ? "\n" : ", and took no NMI\n");
    panic_with(failure);
}

void look_at(u32 cpu, u64 now) {
    const PerCpu* other = smp_cpu(cpu);
    if (other == nullptr) {
        return;
    }
    HangWatch& hang = watches[cpu].hang;
    // Before the look: it may beat again meanwhile.
    const u64 silent_us = hang.silent_us(now);
    const u64 rip = hang.rip();
    switch (hang.look(now, answer_us, holds)) {
        case HangWatch::Look::Nothing:
            break;
        case HangWatch::Look::Ask:
            apic_send_nmi(other->apic_id);
            break;
        case HangWatch::Look::Tell:
            write_hang(cpu, silent_us, rip);
            break;
        case HangWatch::Look::NoAnswer:
            // Its watcher stops the machine in its place, from what it last
            // knew of it.
            stop_hung(cpu, rip, silent_us, false);
    }
}

}

bool watchdog_reserve(u32 count) {
    return watches.reserve(count);
}

void watchdog_arm() {
    if (under_a_hypervisor()) {
        answer_us = kHostedAnswerUs;
    }
    const u64 now = clock_us();
    for (u32 cpu = 0; cpu < watches.size(); ++cpu) {
        Watch& watch = watches[cpu];
        // Only the processors whose timers beat are watched.
        if (watch.hang.beats()) {
            watch.hang.beat(now);
        }
        // No tick goes round before the watch is armed below.
        watch.round.start(cpu);
    }
    __atomic_store_n(&armed, true, __ATOMIC_RELEASE);
    if (smp_online_cpus().next_after(0) == 0) {
        cycle_watch = apic_cycle_nmi_start();
        serial::write(cycle_watch ? "smp: the cycle counter watches cpu 0 for hangs\n"
                                  : "smp: nothing watches cpu 0 for hangs\n");
    }
}

void watchdog_alive() {
    HangWatch& own = watches[this_cpu().cpu_id].hang;
    if (own.beats()) {
        own.beat(clock_us());
    }
}

void watchdog_tick(const TrapFrame&) {
    const u32 self = this_cpu().cpu_id;
    const u64 now = clock_us();
    Watch& own = watches[self];
    own.hang.beat(now);
    if (!__atomic_load_n(&armed, __ATOMIC_ACQUIRE) || panic_underway()) {
        return;
    }
    own.round.tick(self, smp_cpu_count(), [now](u32 cpu) { look_at(cpu, now); });
}

bool watchdog_nmi(const TrapFrame& frame) {
    const u32 self = this_cpu().cpu_id;
    Watch& watch = watches[self];
    const u64 now = clock_us();
    const bool interrupts_on = interrupts_were_on(frame);
    const bool own = cycle_watch && self == 0 && apic_cycle_nmi_taken();
    const HangWatch::Taken taken = own
                                       ? watch.hang.own_nmi(now, interrupts_on, frame.rip)
                                       : watch.hang.nmi(now, interrupts_on, frame.rip, holds);
    switch (taken) {
        case HangWatch::Taken::NotOurs:
            return false;
        case HangWatch::Taken::Seen:
            break;
        case HangWatch::Taken::Tell:
            write_hang(self, watch.hang.silent_us(now), frame.rip);
            break;
        case HangWatch::Taken::Stalled:
        case HangWatch::Taken::Held:
            stalled(watch, self, now, interrupts_on);
            break;
        case HangWatch::Taken::Hung:
            stop_hung(self, frame.rip, watch.hang.silent_us(now), true);
    }
    return true;
}

}
