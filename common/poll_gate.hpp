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

// How often a port that is usually quiet is looked at: the first call is
// due, then every 8 ms while idle, and on every call for a second after a
// byte came in. The state is shared by processors with relaxed atomics, so a
// rare double poll is fine. A clock that reads 0 leaves every call due.
class PollGate {
public:
    static constexpr u64 kIdleUs = 8000;
    static constexpr u64 kActivityUs = 1'000'000;

    // Whether a poll is due at now_us; records that poll when it is.
    bool due(u64 now_us) {
        const u64 last = __atomic_load_n(&last_poll_us_, __ATOMIC_RELAXED);
        const u64 active_until = __atomic_load_n(&active_until_us_, __ATOMIC_RELAXED);
        // A clock not running yet reads 0: nothing to pace by.
        if (now_us != 0 && last != kNever && now_us >= active_until && now_us - last < kIdleUs) {
            return false;
        }
        __atomic_store_n(&last_poll_us_, now_us, __ATOMIC_RELAXED);
        return true;
    }

    // A byte came in at now_us: poll on every call for a second after it.
    void note_activity(u64 now_us) {
        __atomic_store_n(&active_until_us_, now_us + kActivityUs, __ATOMIC_RELAXED);
    }

private:
    static constexpr u64 kNever = ~u64{0};
    u64 last_poll_us_ = kNever;
    u64 active_until_us_ = 0;
};

}
