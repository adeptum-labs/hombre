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

// What a task's Forbid makes of the lists that guard themselves with
// semaphores, as the DOS list does, with several processors. On AmigaOS the
// call that locks such a list for writing also forbids, so a task that walks
// the list under Forbid alone never finds it half changed. Here the writer
// runs on with the others, and the Forbid that would pause it midway waits
// first until no other task that can go on holds the list for writing.
namespace hombre::forbid_gate {

// What the Forbid does at one look at the lists.
enum class Step : u8 {
    Pass,    // no writer keeps it back: it takes effect
    Wait,    // a writer does: it looks again after a turn
    GiveUp,  // a writer did for too long: it takes effect all the same
};

// Whether a semaphore's state names a writer other than the task self: held
// (a nest count above 0) exclusively (an owner is named, which a shared hold
// leaves 0) by another task.
constexpr bool held_for_writing_by_other(i16 nest, u32 owner, u32 self) {
    return nest > 0 && owner != 0 && owner != self;
}

// Whether such a writer keeps the Forbid back: only one that can go on,
// running or ready and not suspended, may be in the middle of a change. One
// that waits leaves the list as it is until it runs again, as on AmigaOS a
// Wait gives the writer's Forbid up; one the Forbid gave up on already is
// taken to be stuck.
constexpr bool keeps_forbid_back(bool runs_or_ready, bool suspended, bool given_up) {
    return runs_or_ready && !suspended && !given_up;
}

// The step for a look that found a writer that keeps the Forbid back, or
// none, after waited_us of the wait, which lasts at most limit_us.
constexpr Step next_step(bool writer, u64 waited_us, u64 limit_us) {
    if (!writer) {
        return Step::Pass;
    }
    return waited_us >= limit_us ? Step::GiveUp : Step::Wait;
}

}
