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

#include "libs/screen_stack.hpp"
#include "check.hpp"

using namespace hombre;
using namespace hombre::screen_stack;

namespace {

// A screen of a 400-row view at row 200 starts at host row 400 of 800, and
// a 256-row one at row 100 at host row 313 (312.5 rounded up).
void first_rows_round_up() {
    CHECK_EQ(first_row(200, 400, 800), 400u);
    CHECK_EQ(first_row(100, 256, 800), 313u);
    CHECK_EQ(first_row(0, 256, 800), 0u);
}

// The front screen at 200 leaves rows 0-399 of 800 to the one behind; a
// third screen at the top shows on nothing then.
void the_screens_behind_show_above_the_front_one() {
    const Stacked screens[] = {{200, 400}, {100, 400}, {0, 400}};
    CHECK_EQ(band_of(screens, 0, 800).top, 400u);
    CHECK_EQ(band_of(screens, 0, 800).bottom, 800u);
    CHECK_EQ(band_of(screens, 1, 800).top, 200u);
    CHECK_EQ(band_of(screens, 1, 800).bottom, 400u);
    CHECK_EQ(band_of(screens, 2, 800).top, 0u);
    CHECK_EQ(band_of(screens, 2, 800).bottom, 200u);
    CHECK_EQ(screen_at(screens, 3, 399, 800), 1u);
    CHECK_EQ(screen_at(screens, 3, 400, 800), 0u);
    CHECK_EQ(screen_at(screens, 3, 0, 800), 2u);
}

// A screen behind one at a lower row shows on nothing: its band is empty.
void a_screen_hidden_below_one_higher_up_has_no_rows() {
    const Stacked screens[] = {{50, 400}, {300, 400}};
    CHECK(band_of(screens, 1, 400).empty());
    CHECK_EQ(screen_at(screens, 2, 20, 400), 2u);
}

// The view's own rows and host rows agree on the screen under a row: a
// pointer at view row y is over the screen drawn at host rows of y.
void view_rows_and_host_rows_agree() {
    const Stacked screens[] = {{37, 256}, {0, 400}};
    for (u32 y = 0; y < 256; ++y) {
        const u32 host = first_row(y, 256, 1000);
        CHECK_EQ(screen_at(screens, 2, y, 256), screen_at(screens, 2, host, 1000));
    }
}

}

int main() {
    first_rows_round_up();
    the_screens_behind_show_above_the_front_one();
    a_screen_hidden_below_one_higher_up_has_no_rows();
    view_rows_and_host_rows_agree();
    return check::finish("test_screen_stack");
}
