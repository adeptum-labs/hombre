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

// The last kEvents events that nobody has read yet, oldest first. Nobody may
// ever read them, so the oldest makes room when a new one finds it full.

namespace hombre {

template <typename Event, u32 kEvents>
class LatestEvents {
public:
    u32 count() const { return count_; }

    void clear() {
        first_ = 0;
        count_ = 0;
    }

    void push(const Event& event) {
        if (count_ == kEvents) {
            first_ = (first_ + 1) % kEvents;
            --count_;
        }
        events_[(first_ + count_) % kEvents] = event;
        ++count_;
    }

    // Takes the oldest event out. False when none waits.
    bool take(Event& out) {
        if (count_ == 0) {
            return false;
        }
        out = events_[first_];
        first_ = (first_ + 1) % kEvents;
        --count_;
        return true;
    }

private:
    Event events_[kEvents]{};
    u32 first_ = 0;
    u32 count_ = 0;
};

}
