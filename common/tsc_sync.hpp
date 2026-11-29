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

// How far apart two processors' time stamp counters are, at least. In each
// round one processor reads its counter (sent), asks the other, which reads
// its own (remote), and reads its counter again once the answer is in
// (received). Counters that agree give sent <= remote <= received; whatever a
// round lies outside that, the counters differ by. A slow round proves less,
// never more than there is.
class TscSkew {
public:
    constexpr void add(u64 sent, u64 remote, u64 received) {
        const u64 apart = remote < sent       ? sent - remote
                          : remote > received ? remote - received
                                              : 0;
        if (apart > ticks_) {
            ticks_ = apart;
        }
    }

    constexpr u64 ticks() const { return ticks_; }

private:
    u64 ticks_ = 0;
};

// Readings of clocks that may differ between processors, as one reading that
// never goes back. Any processor may call, from an interrupt as well.
class MonotonicReading {
public:
    // Returns the largest reading given so far, this one included.
    u64 advance(u64 reading) {
        u64 latest = __atomic_load_n(&latest_, __ATOMIC_RELAXED);
        while (reading > latest) {
            if (__atomic_compare_exchange_n(&latest_, &latest, reading, true, __ATOMIC_RELAXED,
                                            __ATOMIC_RELAXED)) {
                return reading;
            }
        }
        return latest;
    }

private:
    u64 latest_ = 0;
};

}
