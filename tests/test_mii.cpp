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
#include "net/mii.hpp"

using hombre::u32;
using hombre::net::LinkStatus;
using namespace hombre::net::mii;

namespace {

void expect_link(const LinkStatus& link, bool up, u32 mbps, bool full_duplex) {
    CHECK_EQ(link.up, up);
    CHECK_EQ(link.mbps, mbps);
    CHECK_EQ(link.full_duplex, full_duplex);
}

void gigabit_duplex_wins_over_slower_speeds() {
    expect_link(resolve(0x796D, 0x01E1, 0xC5E1, 0x0300, 0x3C00), true, 1000, true);
    expect_link(resolve(0x796D, 0x01E1, 0xC5E1, 0x0300, 0x0400), true, 1000, false);
}

void falls_back_through_100_and_10() {
    expect_link(resolve(0x796D, 0x01E1, 0xC5E1, 0x0000, 0x3C00), true, 100, true);
    expect_link(resolve(0x796D, 0x01E1, 0x4081, 0x0000, 0x3C00), true, 100, false);
    expect_link(resolve(0x796D, 0x01E1, 0x0021, 0x0000, 0x3C00), true, 10, false);
    expect_link(resolve(0x796D, 0x01E1, 0x0041, 0x0000, 0x3C00), true, 10, true);
}

void nothing_common_lands_on_10_half() {
    expect_link(resolve(0x796D, 0x01E1, 0x0001, 0x0000, 0x3C00), true, 10, false);
}

void no_link_or_unfinished_negotiation_is_down() {
    expect_link(resolve(0x7969, 0x01E1, 0xC5E1, 0x0300, 0x3C00), false, 0, false);
    expect_link(resolve(0x794D, 0x01E1, 0xC5E1, 0x0300, 0x3C00), false, 0, false);
}

void advertises_every_copper_speed() {
    CHECK_EQ(advertise_all(), 0x01E1);
}

}

int main() {
    gigabit_duplex_wins_over_slower_speeds();
    falls_back_through_100_and_10();
    nothing_common_lands_on_10_half();
    no_link_or_unfinished_negotiation_is_down();
    advertises_every_copper_speed();
    return check::finish("test_mii");
}
