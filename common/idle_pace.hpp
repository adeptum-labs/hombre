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

#include "types.hpp"

namespace hombre {

// When the boot processor may let its tick come kIdleTickUs apart: every
// task waits on every processor, no program has the display, the sound or
// its interrupts, the system monitor is closed, no input came for a while
// and no key is held, the network has been still for a while, and no timer
// comes due before the slow tick.
inline constexpr u64 kIdleTickUs = 10000;
inline constexpr u64 kInputQuietUs = 500000;
inline constexpr u64 kNetworkQuietUs = 500000;

struct IdleQuiet {
    bool all_cores_idle;
    bool display_taken;
    bool sound;
    bool interrupts_owned;
    bool monitor_open;
    bool keys_held;
    u64 now_us;
    u64 last_input_us;
    u64 next_deadline_us;   // ~0 for none
    u64 last_network_us;    // 0 for none yet
};

constexpr bool boot_tick_may_slow(const IdleQuiet& q) {
    return q.all_cores_idle && !q.display_taken && !q.sound && !q.interrupts_owned &&
           !q.monitor_open && !q.keys_held && q.now_us - q.last_input_us >= kInputQuietUs &&
           q.now_us - q.last_network_us >= kNetworkQuietUs &&
           (q.next_deadline_us == ~u64{0} || q.next_deadline_us > q.now_us + kIdleTickUs + 1000);
}

}
