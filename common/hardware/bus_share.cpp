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

#include "bus_share.hpp"

namespace hombre {

u32 fetch_even_slots(const PlaneFetch& fetch, u32 start) {
    const u32 first = start % 2 == 0 ? start : start + 1;
    const u32 end = start + fetch.clocks;
    u32 slots = 0;
    for (u32 hpos = first; hpos < end; hpos += 2) {
        if (fetch_takes_slot(fetch, start, hpos)) {
            ++slots;
        }
    }
    return slots;
}

u32 bus_free(u64 taken, u32 lines) {
    if (lines == 0) {
        return m68k::kBusFreeOne;
    }
    const u64 slots = static_cast<u64>(lines) * kEvenSlotsPerLine;
    const u64 taken_part = (taken * m68k::kBusFreeOne + slots - 1) / slots;
    if (taken_part >= m68k::kBusFreeOne - m68k::kBusFreeLeast) {
        return m68k::kBusFreeLeast;
    }
    return static_cast<u32>(m68k::kBusFreeOne - taken_part);
}

}
