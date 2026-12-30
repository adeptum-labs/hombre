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

#include "../../nothrow_array.hpp"
#include "../../types.hpp"

// The requests a device could not answer yet, in the order they came. A
// device that waits on something outside exec keeps them here and answers
// them when that something happens.

namespace hombre {

class PendingReads {
public:
    struct Read {
        u32 request = 0;
        u32 task = 0;
        u32 unit = 0;
    };

    void clear() { reads_.clear(); }

    // Queues the read after the ones already there. False when there is no
    // memory, with nothing queued.
    bool add(const Read& read) { return reads_.push_back(read); }

    // The oldest read of the unit, which stays queued. False when the unit
    // has none.
    bool first(u32 unit, Read& out) const {
        for (u32 i = 0; i < reads_.size(); ++i) {
            if (reads_[i].unit == unit) {
                out = reads_[i];
                return true;
            }
        }
        return false;
    }

    // Takes the read of that request out. False when it is not queued.
    bool remove(u32 request) {
        for (u32 i = 0; i < reads_.size(); ++i) {
            if (reads_[i].request == request) {
                reads_.erase(i);
                return true;
            }
        }
        return false;
    }

    // Forgets the reads of the task, without replying to any of them.
    void drop_task(u32 task) {
        for (u32 i = reads_.size(); i > 0; --i) {
            if (reads_[i - 1].task == task) {
                reads_.erase(i - 1);
            }
        }
    }

private:
    NothrowArray<Read> reads_;
};

}  // namespace hombre