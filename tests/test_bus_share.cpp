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

#include <initializer_list>

#include "check.hpp"
#include "hardware/bus_share.hpp"

using namespace hombre;

namespace {

void lores_even_slots_follow_the_plane_count() {
    for (const u32 planes : {1u, 2u, 3u, 4u}) {
        CHECK_EQ(fetch_even_slots(PlaneFetch{planes, 0, true, 0, false, false, 0, 160}, 0x38), 0u);
    }
    CHECK_EQ(fetch_even_slots(PlaneFetch{5, 0, true, 0, false, false, 0, 160}, 0x38), 20u);
    CHECK_EQ(fetch_even_slots(PlaneFetch{6, 0, true, 0, false, false, 0, 160}, 0x38), 40u);
}

void hires_even_slots_follow_the_plane_count() {
    for (const u32 planes : {1u, 2u}) {
        CHECK_EQ(fetch_even_slots(PlaneFetch{planes, 0, true, 0, true, false, 0, 160}, 0x3C), 0u);
    }
    CHECK_EQ(fetch_even_slots(PlaneFetch{3, 0, true, 0, true, false, 0, 160}, 0x3C), 40u);
    CHECK_EQ(fetch_even_slots(PlaneFetch{4, 0, true, 0, true, false, 0, 160}, 0x3C), 80u);
}

void aga_even_slots_follow_the_plane_count_and_fetch_width() {
    CHECK_EQ(fetch_even_slots(PlaneFetch{1, 0, true, 0, false, true, 0, 160}, 0x3C), 0u);
    CHECK_EQ(fetch_even_slots(PlaneFetch{2, 0, true, 0, false, true, 0, 160}, 0x3C), 80u);
    CHECK_EQ(fetch_even_slots(PlaneFetch{8, 0, true, 0, false, false, 2, 160}, 0x38), 20u);
    CHECK_EQ(fetch_even_slots(PlaneFetch{0, 0, true, 0, false, false, 0, 160}, 0x38), 0u);
}

void bus_free_rounds_the_taken_share_up() {
    CHECK_EQ(bus_free(256 * 80, 313), 436u);
    CHECK_EQ(bus_free(0, 256), 1024u);
    CHECK_EQ(bus_free(313 * 114, 313), 16u);
    CHECK_EQ(bus_free(0, 0), 1024u);
    CHECK_EQ(bus_free(300000, 0), 1024u);
}

void more_taken_never_raises_the_share() {
    u32 previous = m68k::kBusFreeOne;
    for (const u64 taken : {0ull, 1000ull, 5000ull, 10000ull, 20000ull, 35000ull, 40000ull}) {
        const u32 free = bus_free(taken, 256);
        CHECK(free <= previous);
        CHECK(free >= m68k::kBusFreeLeast);
        CHECK(free <= m68k::kBusFreeOne);
        previous = free;
    }
}

void repeated_calls_give_the_same_slots() {
    const PlaneFetch six{6, 0, true, 0, false, false, 0, 160};
    CHECK_EQ(fetch_even_slots(six, 0x38), 40u);
    CHECK_EQ(fetch_even_slots(six, 0x38), 40u);
    CHECK_EQ(fetch_even_slots(six, 0x39), 80u);
    CHECK_EQ(fetch_even_slots(PlaneFetch{3, 0, true, 0, true, false, 0, 160}, 0x3C), 40u);
    CHECK_EQ(fetch_even_slots(six, 0x38), 40u);
}

}

int main() {
    lores_even_slots_follow_the_plane_count();
    hires_even_slots_follow_the_plane_count();
    aga_even_slots_follow_the_plane_count_and_fetch_width();
    bus_free_rounds_the_taken_share_up();
    more_taken_never_raises_the_share();
    repeated_calls_give_the_same_slots();
    return check::finish("test_bus_share");
}
