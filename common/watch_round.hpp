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

// Which of the other processors one looks at on each tick of its timer: all
// of a few, and of more so many at a time, going round, so that a tick takes
// no longer however many there are. Each look fetches a line that the other
// writes at every tick of its own.
//
// Idle processors tick ten times a second, so the round of one can take
// seconds. Each starts behind its own number instead of all at the same one:
// while they tick alike, every processor is looked at by kLooks others in
// each period, by a different one each time.
class WatchRound {
public:
    static constexpr u32 kLooks = 8;

    void start(u32 self) { last_ = self; }

    // Calls look with the number of each processor this tick looks at, of
    // those below cpus, self among them.
    template <typename Fn>
    void tick(u32 self, u32 cpus, Fn&& look) {
        const u32 others = cpus - 1;
        u32 cpu = last_;
        for (u32 looks = others < kLooks ? others : kLooks; looks != 0; --looks) {
            do {
                cpu = cpu < others ? cpu + 1 : 0;
            } while (cpu == self);
            look(cpu);
        }
        last_ = cpu;
    }

private:
    // The one looked at last.
    u32 last_ = 0;
};

}
