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

#include "../common/types.hpp"
#include "mmio.hpp"

namespace hombre {

inline constexpr u8 kApicTimerVector = 0x40;
// What one CPU sends another: one that only ends a halt, and one that asks
// for a TLB shootdown.
inline constexpr u8 kIpiWakeVector = 0xC0;
inline constexpr u8 kIpiTlbVector = 0xE0;
inline constexpr u8 kApicSpuriousVector = 0xFF;
inline constexpr u32 kApicTimerHz = 1000;
// The rate of the timer while a CPU's halt needs no tick.
inline constexpr u32 kApicSlowTimerHz = 10;
// The rate of the boot CPU's timer while the whole machine is idle.
inline constexpr u32 kApicIdleTimerHz = 100;
inline constexpr u64 kApicReschedTicks = 4;

inline void irq_enable() {
    asm volatile("sti" : : : "memory");
}

inline void irq_disable() {
    asm volatile("cli" : : : "memory");
}

// The interrupt flag among those irq_save answers.
inline constexpr u64 kRflagsInterrupt = 1ull << 9;

inline u64 irq_save() {
    u64 flags;
    asm volatile("pushfq; popq %0; cli" : "=r"(flags) : : "memory");
    return flags;
}

inline void irq_restore(u64 flags) {
    if ((flags & kRflagsInterrupt) != 0) {
        irq_enable();
    }
}

// Remaps the legacy 8259 PICs to vectors 0x20..0x2F and masks every IRQ line.
void pic_mask_all();

// Detects the machine's APIC mode (preferring x2APIC over xAPIC MMIO) and
// calibrates the boot CPU's timer against the TSC clock: once, before any CPU
// starts its own LAPIC. Returns false when no APIC is present or calibration
// fails.
bool apic_init_machine(MmioMapper& mmio);

// Enables the calling CPU's LAPIC and starts its 1000 Hz periodic interrupt
// on vector 0x40 with the machine's calibrated count. Leaves interrupts
// disabled.
bool apic_init_cpu();

// Enables an application processor's LAPIC as the boot CPU's is: the same
// mode, spurious vector, task priority 0, masked LINT and error lines, and the
// 1000 Hz periodic interrupt. Leaves interrupts disabled. False before the
// calibration.
bool apic_init_ap();

// True when the machine's APIC runs in x2APIC mode.
bool apic_x2apic();

// The calling CPU's APIC id as CPUID reports it.
u32 apic_cpu_id();

// Sends INIT to the processor with this APIC id.
void apic_send_init(u32 apic_id);

// Sends STARTUP for `page` in the first MiB.
void apic_send_startup(u32 apic_id, u32 page);

// Sends the interrupt `vector`, or a non-maskable interrupt, to the one CPU
// with this APIC id.
void apic_send_ipi(u32 apic_id, u8 vector);
void apic_send_nmi(u32 apic_id);

// Ends the interrupt the calling CPU's LAPIC delivered last.
void apic_eoi();

// Masks and stops the calling CPU's timer and ends every interrupt still in
// service, for a warm restart: the next kernel finds the LAPIC taking any
// vector again and starts the timer itself. The APIC stays enabled, in the
// mode it is in.
void apic_quiesce();

// Has the calling CPU take an NMI each time it has run about 2^31 cycles,
// from the first general performance counter: a watch on a processor that
// no other one can watch. False, changing nothing, where the processor has
// no architectural performance monitoring that counts its cycles.
bool apic_cycle_nmi_start();

// For an NMI on that CPU: true when the counter wrapped, and it was set to
// count again.
bool apic_cycle_nmi_taken();

// Stops those NMIs.
void apic_cycle_nmi_stop();

// For a machine that stopped after a failure: ends every interrupt still in
// service on the calling CPU and has its timer interrupt come at 1000 Hz
// again, whatever rate it ran at. False, changing nothing, while the APIC
// timer has not been started.
bool apic_restart_timer();

// True once the LAPIC periodic timer has been started.
bool apic_active();

// What one interrupt of the calling CPU's timer was.
struct TimerIrq {
    bool tick;       // a tick, counted; false for an early wake
    bool slice_end;  // the tick ends a time slice
};

// Takes the calling CPU's timer interrupt: counts a tick and whether it ends a
// time slice, or tells an early wake that is no tick; sends EOI either way.
TimerIrq apic_handle_timer_irq();

// apic_slow_timer_to slows the calling CPU's running timer to hz.
// apic_resume_timer has it go on at kApicTimerHz, first with what was left of
// the period the slowing cut short.
void apic_slow_timer_to(u32 hz);
void apic_slow_timer();
void apic_resume_timer();

// With interrupts off: makes sure the calling CPU takes a timer
// interrupt within us microseconds. One armed for it is no tick, and the
// tick still comes when it would have. True when an interrupt comes by
// then; false while the timer does not run, or runs slow. The wake stays
// armed when something else ends a halt first: taking it back would take
// with it a later one that it replaced, and left to come it has the early
// wake's hook arm that one again.
bool apic_wake_within_us(u64 us);

u64 timer_ticks();

// The microseconds until the calling CPU's next timer interrupt, from its
// timer's current count, in us; false when its timer does not run at the
// normal rate. Call with interrupts off.
bool apic_us_to_tick(u64& us);

// Atomically reads and clears the reschedule flag set every four timer ticks.
bool take_need_resched();

// Enables interrupts and halts until the next interrupt when the APIC timer is
// active, or issues a single pause instruction otherwise.
void idle_wait();

// Whether the interrupted code waits halted in idle_wait.
bool cpu_halted();

}
