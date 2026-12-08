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

#include "../common/wake_backoff.hpp"
#include "clock.hpp"
#include "nap.hpp"

namespace hombre {

// A transfer that ends within this is not worth a halt, whose wake costs
// more than it saves: the processor looks for it that long first.
inline constexpr u64 kIoSpinUs = 200;

// Waits until done() holds or timeout_us pass: first spinning for up to
// kIoSpinUs, then halted between looks where the processor can halt
// (nap_unless), with timer wakes kIoFirstNapUs apart at first and up to
// kIoMostNapUs. done() is looked at with
// interrupts off; it may take what it finds (a completion), as it is
// asked once more only when it said no. Without a clock, a count of
// pauses stands in for the time, as the drivers counted before. True when
// done.
template <typename Done>
bool io_wait(Done done, u64 timeout_us) {
    if (done()) {
        return true;
    }
    if (clock_us() == 0) {
        for (u64 i = 0, limit = timeout_us << 6; i < limit; ++i) {
            asm volatile("pause");
            if (done()) {
                return true;
            }
        }
        return false;
    }
    const Deadline end = deadline_in_us(timeout_us);
    const Deadline spun = deadline_in_us(timeout_us < kIoSpinUs ? timeout_us : kIoSpinUs);
    while (!expired(spun)) {
        asm volatile("pause");
        if (done()) {
            return true;
        }
    }
    WakeBackoff backoff(kIoFirstNapUs, kIoMostNapUs);
    for (;;) {
        const u64 now = clock_us();
        if (now >= end.end_us) {
            return false;
        }
        bool finished = false;
        nap_unless([&] { return finished = done(); }, backoff.next(end.end_us - now));
        if (finished || done()) {
            return true;
        }
    }
}

}
