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
// A halt may also arm a one-shot that comes before the next tick, which only
// wakes the processor: the period under way is cut in two, and the rest of it
// follows the wake, so the tick still comes when it would have.
//
// Timer is the processor's own: left() is what the period under way has still
// to count, 0 once a single one has run out; pending() tells whether an
// interrupt of it has fired and not been taken yet; periodic(count) and
// once(count) start periods of count anew, repeated or not. The caller keeps
// interrupts off around these calls, and hands every timer interrupt to tick.
class TickPace {
public:
    // Ticks come slow_period counts apart from here on. period is the normal
    // one.
    template <typename Timer>
    void slow(Timer& timer, u32 period, u32 slow_period) {
        if (state_ == State::Slow) {
            return;
        }
        const u32 left = timer.left();
        if (state_ == State::Early) {
            const bool on_way = timer.pending() || left == 0;
            left_ = (on_way ? 0 : left) + rest_;
            owed_ = on_way;
        } else {
            // A period that ran out has its tick on the way.
            left_ = left != 0 ? left : period;
        }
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

    // Has an interrupt come within count counts, one that is no tick, unless
    // the tick or another one comes by then anyway. True when an interrupt is
    // sure to come within count; false while ticks come slow, and then
    // nothing changes.
    template <typename Timer>
    bool wake_in(Timer& timer, u32 count) {
        if (state_ == State::Slow) {
            return false;
        }
        if (timer.pending()) {
            return true;
        }
        const u32 left = timer.left();
        // A periodic timer may have wrapped since the look above: left is
        // then of the next period, and the tick is on the way.
        if (left == 0 || timer.pending()) {
            return true;  // an interrupt is on the way
        }
        // A timer counts at least once.
        const u32 wake = count == 0 ? 1 : count;
        if (wake >= left) {
            return true;  // what is armed, the tick or a wake, comes first
        }
        const u32 to_tick = state_ == State::Early ? left + rest_ : left;
        rest_ = to_tick - wake;
        timer.once(wake);
        state_ = State::Early;
        return true;
    }

    // Takes a wake that has not come back: the tick comes when it would have.
    // One whose interrupt is on its way is left to tick().
    template <typename Timer>
    void wake_off(Timer& timer) {
        if (state_ != State::Early || timer.pending()) {
            return;
        }
        const u32 left = timer.left();
        if (left == 0) {
            return;
        }
        timer.once(left + rest_);
        state_ = State::Resumed;
    }

    // Counts to the next tick, while ticks do not come slow.
    template <typename Timer>
    u32 to_tick(const Timer& timer) const {
        if (timer.pending()) {
            return 0;
        }
        return state_ == State::Early ? timer.left() + rest_ : timer.left();
    }

    // Answers whether the interrupt that came was a tick.
    template <typename Timer>
    bool tick(Timer& timer, u32 period) {
        if (owed_) {
            owed_ = false;
            return false;
        }
        if (state_ == State::Early) {
            timer.once(rest_);
            state_ = State::Resumed;
            return false;
        }
        if (state_ == State::Resumed) {
            timer.periodic(period);
            state_ = State::Normal;
        }
        return true;
    }

private:
    // Early: a one-shot that ends in a wake, which is no tick; rest_ counts
    // from that wake to the tick. Resumed while the single period that ends
    // the one put by runs.
    enum class State : u8 { Normal, Slow, Resumed, Early };

    State state_ = State::Normal;
    u32 left_ = 0;
    u32 rest_ = 0;
    // An interrupt of a wake is on its way although the state has moved on:
    // the next tick() it brings is no tick.
    bool owed_ = false;
};

}
