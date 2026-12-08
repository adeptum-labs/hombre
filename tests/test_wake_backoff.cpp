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

#include "check.hpp"
#include "wake_backoff.hpp"

using namespace hombre;

namespace {

void napping_doubles_up_to_the_most() {
    WakeBackoff b(20, 1000);
    const u64 expected[] = {20, 40, 80, 160, 320, 640, 1000, 1000};
    for (u64 nap : expected) {
        CHECK_EQ(b.next(1000000), nap);
    }
    // Once at the most, a shorter wait is taken whole.
    CHECK_EQ(b.next(50), 50u);
    CHECK_EQ(b.next(0), 0u);
}

void a_short_nap_still_grows_the_next() {
    WakeBackoff c(20, 1000);
    CHECK_EQ(c.next(10), 10u);
    CHECK_EQ(c.next(1000000), 40u);
}

}

int main() {
    napping_doubles_up_to_the_most();
    a_short_nap_still_grows_the_next();
    return check::finish("test_wake_backoff");
}
