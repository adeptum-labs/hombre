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

#include "forbid_gate.hpp"
#include "check.hpp"

using namespace hombre;
using namespace hombre::forbid_gate;

namespace {

constexpr u32 kSelf = 0x1000;
constexpr u32 kOther = 0x2000;

// Only another task's exclusive hold is a writer: not a free semaphore, not
// a shared hold, which names no owner, and not the task's own.
void only_another_tasks_exclusive_hold_is_a_writer() {
    CHECK(held_for_writing_by_other(1, kOther, kSelf));
    CHECK(held_for_writing_by_other(3, kOther, kSelf));
    CHECK(!held_for_writing_by_other(0, kOther, kSelf));
    CHECK(!held_for_writing_by_other(-1, kOther, kSelf));
    CHECK(!held_for_writing_by_other(2, 0, kSelf));
    CHECK(!held_for_writing_by_other(1, kSelf, kSelf));
}

// A writer that runs or is ready keeps the Forbid back; one that waits, is
// suspended or was given up on does not.
void only_a_writer_that_can_go_on_keeps_the_forbid_back() {
    CHECK(keeps_forbid_back(true, false, false));
    CHECK(!keeps_forbid_back(false, false, false));
    CHECK(!keeps_forbid_back(true, true, false));
    CHECK(!keeps_forbid_back(true, false, true));
}

// No writer lets the Forbid pass at once; a writer makes it wait until the
// limit, and from then on it gives up.
void the_wait_ends_with_the_writer_or_at_the_limit() {
    CHECK_EQ(next_step(false, 0, 500), Step::Pass);
    CHECK_EQ(next_step(false, 900, 500), Step::Pass);
    CHECK_EQ(next_step(true, 0, 500), Step::Wait);
    CHECK_EQ(next_step(true, 499, 500), Step::Wait);
    CHECK_EQ(next_step(true, 500, 500), Step::GiveUp);
    CHECK_EQ(next_step(true, 10000, 500), Step::GiveUp);
}

}

int main() {
    only_another_tasks_exclusive_hold_is_a_writer();
    only_a_writer_that_can_go_on_keeps_the_forbid_back();
    the_wait_ends_with_the_writer_or_at_the_limit();
    return check::finish("test_forbid_gate");
}
