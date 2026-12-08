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
#include "apic.hpp"

namespace hombre {

// With interrupts off: halts the calling processor until the next
// interrupt, takes it, and returns with interrupts on. Marks the processor
// halted meanwhile, for the CPU meter.
void halt_irqs_off();

// Halts until the next interrupt, unless ready() holds already; ready is
// looked at with interrupts off, so whatever an interrupt makes ready after
// that look ends the halt. The next timer interrupt ends it at the latest,
// and one is armed to come within max_us when that is not ~0, so the halt
// ends by then too. Where interrupts are off, or no timer runs that could
// end a halt, it pauses once instead and leaves interrupts as they were.
// Otherwise interrupts are on afterwards.
template <typename Ready>
void nap_unless(Ready ready, u64 max_us = ~0ull) {
    const u64 flags = irq_save();
    if ((flags & kRflagsInterrupt) == 0 || !apic_active()) {
        irq_restore(flags);
        asm volatile("pause");
        return;
    }
    if (ready()) {
        irq_enable();
        return;
    }
    if (max_us != ~0ull) {
        (void)apic_wake_within_us(max_us);
    }
    halt_irqs_off();
    if (max_us != ~0ull) {
        irq_disable();
        apic_cancel_wake();
        irq_enable();
    }
}

inline void nap() {
    nap_unless([] { return false; });
}

// Halts until an interrupt comes, but no longer than max_us.
inline void nap_us(u64 max_us) {
    nap_unless([] { return false; }, max_us);
}

// Waits at least us microseconds, halted between timer interrupts where
// nap can halt, and as delay_us does where it cannot. The timer is woken at
// the deadline, so the wait ends within the wake latency of it, except while
// ticks come slow, when it ends at the next one. For waits of a millisecond
// and more; a shorter one stays delay_us.
void sleep_us(u64 us);

}
