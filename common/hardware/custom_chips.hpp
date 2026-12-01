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

#include "../types.hpp"

// The custom registers below 0xDFF000 that software polls: the beam position,
// the chip identities, and the read and set/clear pairs of DMACON, INTENA,
// INTREQ and ADKCON. Nothing acts on the interrupt and DMA bits yet; they are
// kept so that a set followed by a clear reads back the way it was written.

namespace hombre {

class CustomChips {
public:
    static constexpr u16 kDmaconMask = 0x07FF;
    static constexpr u16 kIntMask = 0x7FFF;

    void reset();
    u16 read_word(u32 addr, u64 now_us);
    void write_word(u32 addr, u16 value);

private:
    u16 dmacon_;
    u16 intena_;
    u16 intreq_;
    u16 adkcon_;
};

}
