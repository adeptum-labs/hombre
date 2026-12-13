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

#include "bios/display.hpp"
#include "boot_log.hpp"
#include "check.hpp"

using namespace hombre;

namespace {

void loader_keys_give_flags() {
    CHECK_EQ(boot_key_flags(0x00), 0u);
    CHECK_EQ(boot_key_flags(0x08), kBootFlagForceVesa);
    CHECK_EQ(boot_key_flags(0x04), kBootFlagCareful);
    CHECK_EQ(boot_key_flags(0x0C), kBootFlagForceVesa | kBootFlagCareful);
    // Shift and the lock states ask for nothing.
    CHECK_EQ(boot_key_flags(0x03), 0u);
    CHECK_EQ(boot_key_flags(0xF0), 0u);
}

void either_shift_key_counts() {
    CHECK(!boot_shift_in(0x00));
    CHECK(boot_shift_in(0x01));
    CHECK(boot_shift_in(0x02));
    CHECK(boot_shift_in(0x03));
    // Ctrl, Alt and the lock states are no Shift.
    CHECK(!boot_shift_in(0xFC));
}

void only_a_new_key_counts() {
    const u8 none[8] = {};
    const u8 ctrl[8] = {0x01, 0, 0, 0, 0, 0, 0, 0};
    const u8 enter[8] = {0, 0, 0x28, 0, 0, 0, 0, 0};
    const u8 ctrl_enter[8] = {0x01, 0, 0x28, 0, 0, 0, 0, 0};
    const u8 enter_space[8] = {0, 0, 0x28, 0x2C, 0, 0, 0, 0};
    const u8 rollover[8] = {0, 0, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01};
    CHECK(!key_newly_down(none, none));
    CHECK(!key_newly_down(none, ctrl));
    CHECK(key_newly_down(none, enter));
    CHECK(key_newly_down(ctrl, ctrl_enter));
    CHECK(!key_newly_down(enter, enter));
    CHECK(!key_newly_down(ctrl_enter, enter));
    CHECK(key_newly_down(enter, enter_space));
    CHECK(!key_newly_down(enter_space, enter));
    CHECK(!key_newly_down(none, rollover));
}

}

int main() {
    loader_keys_give_flags();
    either_shift_key_counts();
    only_a_new_key_counts();
    return check::finish("test_boot_keys");
}
