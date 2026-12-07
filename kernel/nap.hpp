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
// that look ends the halt. The next timer tick ends it at the latest.
// Where interrupts are off, or no timer runs that could end a halt, it
// pauses once instead and leaves interrupts as they were. Otherwise
// interrupts are on afterwards.
template <typename Ready>
void nap_unless(Ready ready) {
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
    halt_irqs_off();
}

inline void nap() {
    nap_unless([] { return false; });
}

// Waits at least us microseconds, halted between timer interrupts where
// nap can halt, and as delay_us does where it cannot. Ends up to one tick
// late. For waits of a millisecond and more; a shorter one stays delay_us.
void sleep_us(u64 us);

}
