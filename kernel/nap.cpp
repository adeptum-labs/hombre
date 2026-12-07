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

#include "nap.hpp"
#include "clock.hpp"
#include "percpu.hpp"

namespace hombre {

void halt_irqs_off() {
    PerCpu& cpu = this_cpu();
    cpu.halted = true;
    asm volatile("sti; hlt" : : : "memory");
    cpu.halted = false;
}

void sleep_us(u64 us) {
    // Without a counter rate no deadline passes: as delay_us, do not wait.
    if (clock_ticks_to_us(1000000) == 0) {
        return;
    }
    // On this processor's counter alone, as delay_us counts: a sleep in
    // kernel code stays on the processor it began on.
    const LocalDeadline end = local_deadline_in_us(us);
    while (!expired(end)) {
        nap_unless([&end] { return expired(end); }, left_us(end));
    }
}

}
