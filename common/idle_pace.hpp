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

inline constexpr u64 kPaceShortestHaltUs = 20;
enum class PaceHaltPlan : u8 { Refuse, HaltToInterrupt, HaltOneShot };

// How a paced processor's halt until until_us keeps to its clock: a halt
// shorter than a host timer can give is refused; core 0 showing the chip set
// display halts only to its next tick, and only when the tick is known and
// not past until_us; elsewhere a one-shot ends the halt, waking late only
// giving the task credit.
constexpr PaceHaltPlan pace_halt_plan(bool boot_display, u64 now_us, u64 until_us, u64 to_tick_us,
                                      bool tick_known) {
    if (until_us <= now_us + kPaceShortestHaltUs) {
        return PaceHaltPlan::Refuse;
    }
    if (boot_display) {
        return tick_known && now_us + to_tick_us <= until_us ? PaceHaltPlan::HaltToInterrupt
                                                            : PaceHaltPlan::Refuse;
    }
    return PaceHaltPlan::HaltOneShot;
}

enum class IdleHaltPlan : u8 { Spin, HaltToInterrupt, HaltOneShot };

// How a core waiting on the m68k side halts until until_us, ~0 for none. Core 0
// showing the chip set display never arms a one-shot wake, which came late
// there; it halts only to its next tick, the tick, an IPI or a device
// interrupt, and a wait whose end is not beyond the next tick plus margin_us
// spins, the last tick before the end spinning at most 1.25 ms. Elsewhere a
// wait with an end arms a one-shot margin_us before it, or spins within that
// margin; a wait without an end halts to the next interrupt while the timer
// runs at its normal rate.
constexpr IdleHaltPlan boot_halt_plan(bool boot_display, u64 now_us, u64 until_us, u64 to_tick_us,
                                      bool tick_known, u64 margin_us) {
    if (until_us == ~u64{0}) {
        return tick_known ? IdleHaltPlan::HaltToInterrupt : IdleHaltPlan::Spin;
    }
    if (boot_display) {
        return tick_known && until_us > now_us + to_tick_us + margin_us
                   ? IdleHaltPlan::HaltToInterrupt
                   : IdleHaltPlan::Spin;
    }
    return now_us + margin_us >= until_us ? IdleHaltPlan::Spin : IdleHaltPlan::HaltOneShot;
}

}
