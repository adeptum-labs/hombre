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

// The rate of a processor's local timer: the normal one, and a slow one for a
// halt that needs no tick. What is left of the normal period under way is put
// by meanwhile and passes afterwards. So the normal ticks come once for each
// period the processor spends outside slow stretches, however short each one
// is, and what is counted at those ticks stays true.
//
// Timer is the processor's own: left() is what the period under way has still
// to count, 0 once a single one has run out; periodic(count) and once(count)
// start periods of count anew, repeated or not. The caller keeps interrupts
// off around slow and resume, and hands every timer interrupt to tick.
class TickPace {
public:
    // Ticks come slow_period counts apart from here on. period is the normal
    // one.
    template <typename Timer>
    void slow(Timer& timer, u32 period, u32 slow_period) {
        if (state_ == State::Slow) {
            return;
        }
        // A period that ran out has its tick on the way.
        const u32 left = timer.left();
        left_ = left != 0 ? left : period;
        timer.periodic(slow_period);
        state_ = State::Slow;
    }

    // The rest of the period put by, and normal ones after it.
    template <typename Timer>
    void resume(Timer& timer) {
        if (state_ != State::Slow) {
            return;
        }
        timer.once(left_);
        state_ = State::Resumed;
    }

    // Whether ticks come slow_period counts apart now.
    bool slowed() const { return state_ == State::Slow; }

    template <typename Timer>
    void tick(Timer& timer, u32 period) {
        if (state_ == State::Resumed) {
            timer.periodic(period);
            state_ = State::Normal;
        }
    }

private:
    // Resumed while the single period that ends the one put by runs.
    enum class State : u8 { Normal, Slow, Resumed };

    State state_ = State::Normal;
    u32 left_ = 0;
};

}
