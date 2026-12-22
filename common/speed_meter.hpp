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

// The speed one processor's translated code ran at, in tenths of a MHz as a
// 68000 or 68020 would count it.
class SpeedMeter {
public:
    static constexpr u64 kWindowUs = 1000000;     // a figure is worked out over at least this long
    static constexpr u64 kStaleUs = 5000000;      // after a longer gap nobody watched; start over
    static constexpr u32 kMinBusyPermille = 50;   // unpaced busy below this shows none
    static constexpr u32 kMinPacedTenths = 5;     // paced under 0.5 MHz shows none

    // The figure now in tenths of a MHz, 0 for none.
    constexpr u32 tenths() const { return tenths_; }

    // Forgets what it measured, for a change of the processor's mode: the
    // next update starts a window afresh.
    constexpr void restart() {
        started_ = false;
        tenths_ = 0;
    }

    // Looks at the counters and the clock, in microseconds. cycles is every
    // cycle run so far, paced those of them run while paced, busy_permille the
    // processor's busy share of its last window. Returns the figure.
    constexpr u32 update(u64 cycles, u64 paced, u64 now_us, u32 busy_permille);

private:
    u64 last_cycles_ = 0;
    u64 last_paced_ = 0;
    u64 last_us_ = 0;
    bool started_ = false;
    u32 tenths_ = 0;
};

// Tenths of a MHz for one window: d_cycles run in d_us, d_paced of them paced,
// with busy_permille as the busy share. 0 for none.
constexpr u32 speed_sample(u64 d_cycles, u64 d_paced, u64 d_us, u32 busy_permille) {
    if (d_us == 0 || d_cycles == 0) {
        return 0;
    }
    // At least half the cycles paced means the clock set the speed.
    const bool paced = d_paced > 0 && d_paced >= d_cycles / 2 + d_cycles % 2;
    const u32 busy = busy_permille > 1000u ? 1000u : busy_permille;
    if (!paced && busy < SpeedMeter::kMinBusyPermille) {
        return 0;
    }
    // d_cycles * 10 * 1000 stays under 2^57 for d_cycles up to 2^43.
    const u64 num = d_cycles * (paced ? 10u : 10000u);
    const u64 den = paced ? d_us : d_us * busy;
    const u64 q = num / den;
    const u64 r = num % den;
    const u64 tenths = q + (r >= den - r ? 1 : 0);
    if (paced && tenths < SpeedMeter::kMinPacedTenths) {
        return 0;
    }
    return tenths > 0xFFFFFFFFu ? 0xFFFFFFFFu : static_cast<u32>(tenths);
}

constexpr u32 SpeedMeter::update(u64 cycles, u64 paced, u64 now_us, u32 busy_permille) {
    if (!started_ || now_us - last_us_ > kStaleUs || cycles < last_cycles_ ||
        paced < last_paced_) {
        last_cycles_ = cycles;
        last_paced_ = paced;
        last_us_ = now_us;
        started_ = true;
        tenths_ = 0;
        return 0;
    }
    if (now_us - last_us_ < kWindowUs) {
        return tenths_;
    }
    const u32 sample = speed_sample(cycles - last_cycles_, paced - last_paced_,
                                    now_us - last_us_, busy_permille);
    if (sample == 0) {
        tenths_ = 0;
    } else if (tenths_ == 0) {
        tenths_ = sample;
    } else {
        const u64 smoothed = (3 * static_cast<u64>(tenths_) + sample + 2) / 4;
        if (smoothed != tenths_) {
            tenths_ = static_cast<u32>(smoothed);
        } else if (sample != tenths_) {
            tenths_ = sample > tenths_ ? tenths_ + 1 : tenths_ - 1;
        }
    }
    last_cycles_ = cycles;
    last_paced_ = paced;
    last_us_ = now_us;
    return tenths_;
}

}