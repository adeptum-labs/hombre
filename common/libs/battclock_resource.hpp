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

#include "../m68k_cpu.hpp"
#include "../types.hpp"
#include "exec.hpp"

// battclock.resource written in C++: the battery-backed clock chip, which
// the PC's real-time clock stands in for. The clock reads 0 until the
// kernel sets it from that clock, as a clock chip that holds no valid date;
// from then on it counts seconds since 1978 with the host time. Programs
// that find the resource ask it for the time instead of probing the clock
// chip's registers themselves.

namespace hombre {

namespace battclock_lvo {
constexpr u32 ResetBattClock = 6;
constexpr u32 ReadBattClock = 12;
constexpr u32 WriteBattClock = 18;
constexpr u32 Private1 = 24;
constexpr u32 Private2 = 30;
constexpr u32 Last = 30;
}

class BattClockResource {
public:
    // The host time in microseconds.
    using ClockFn = u64 (*)(void* ctx);

    // Makes battclock.resource and adds it to exec's resource list. exec
    // must be initialised. False if exec runs out of memory or native ids.
    // helper: makes the resource itself, no resource function
    bool init(m68k::Machine& m, Exec& exec, ClockFn now_us, void* ctx);

    // Sets the clock to seconds since 1 January 1978, from now on.
    // helper: sets the clock from the machine's real-time clock
    void set_time(u32 seconds);

    // helper: gives the base
    u32 base() const { return base_; }

private:
    friend struct BattClockNatives;
    static constexpr u32 kVectors = battclock_lvo::Last / 6;

    // The seconds since 1978 the clock shows now, 0 before it is set.
    u32 seconds_now() const;

    ClockFn now_us_ = nullptr;
    void* clock_ctx_ = nullptr;
    u32 base_ = 0;
    bool set_ = false;
    u32 seconds_ = 0;  // what the clock showed at set_at_us_
    u64 set_at_us_ = 0;
    NativeVector vectors_[kVectors]{};
};

}
