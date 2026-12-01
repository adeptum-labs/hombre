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

#include "relaxed.hpp"
#include "video_timing.hpp"

// The custom registers from 0xDFF000 that software polls: the beam position,
// the chip identities of the standard the machine runs at, the pulled-up inputs, and the read and set/clear pairs
// of DMACON, INTENA, INTREQ and ADKCON. Nothing acts on the interrupt and DMA
// bits yet; they are kept so that a set followed by a clear reads back the way
// it was written.

namespace hombre {

class CustomChips {
public:
    static constexpr u32 kRegisterMask = 0x1FE;

    static constexpr u32 DMACONR = 0x002;
    static constexpr u32 VPOSR = 0x004;
    static constexpr u32 VHPOSR = 0x006;
    static constexpr u32 ADKCONR = 0x010;
    static constexpr u32 POTGOR = 0x016;
    static constexpr u32 SERDATR = 0x018;
    static constexpr u32 INTENAR = 0x01C;
    static constexpr u32 INTREQR = 0x01E;
    static constexpr u32 DENISEID = 0x07C;

    static constexpr u32 DMACON = 0x096;
    static constexpr u32 INTENA = 0x09A;
    static constexpr u32 INTREQ = 0x09C;
    static constexpr u32 ADKCON = 0x09E;

    static constexpr u16 kLongFrame = 0x8000;
    static constexpr u16 kSetClear = 0x8000;
    static constexpr u16 kDmaconMask = 0x07FF;
    static constexpr u16 kIntMask = 0x7FFF;
    static constexpr u16 kAdkconMask = 0x7FFF;

    void reset();
    u16 read_word(u32 reg, const VideoNow& video);
    void write_word(u32 reg, u16 value);

private:
    Relaxed<u16> dmacon_;
    Relaxed<u16> intena_;
    Relaxed<u16> intreq_;
    Relaxed<u16> adkcon_;
};

}
