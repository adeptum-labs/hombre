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
// the chip identities of the standard the machine runs at, the pulled-up
// inputs, and the read and set/clear pairs of DMACON, INTENA, INTREQ and
// ADKCON. Beside them the write-only registers of the copper and of the
// display's background: they read zero, as on the chips, and keep what was
// written, by the processor or by the copper, for the copper and the
// display to read. Of the DMA bits only the copper's are acted on; nothing
// acts on the interrupt bits yet.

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
    static constexpr u32 COPCON = 0x02E;
    static constexpr u32 DENISEID = 0x07C;
    static constexpr u32 COP1LCH = 0x080;
    static constexpr u32 COP1LCL = 0x082;
    static constexpr u32 COP2LCH = 0x084;
    static constexpr u32 COP2LCL = 0x086;
    static constexpr u32 COPJMP1 = 0x088;
    static constexpr u32 COPJMP2 = 0x08A;
    static constexpr u32 DIWSTRT = 0x08E;
    static constexpr u32 DIWSTOP = 0x090;

    static constexpr u32 DMACON = 0x096;
    static constexpr u32 INTENA = 0x09A;
    static constexpr u32 INTREQ = 0x09C;
    static constexpr u32 ADKCON = 0x09E;
    static constexpr u32 BPLCON0 = 0x100;
    static constexpr u32 COLOR00 = 0x180;
    static constexpr u32 kColours = 32;

    static constexpr u16 kLongFrame = 0x8000;
    static constexpr u16 kSetClear = 0x8000;
    static constexpr u16 kDmaconMask = 0x07FF;
    static constexpr u16 kIntMask = 0x7FFF;
    static constexpr u16 kAdkconMask = 0x7FFF;
    static constexpr u16 kColourMask = 0x0FFF;
    static constexpr u16 kDmaEnable = 0x0200;   // DMAEN
    static constexpr u16 kCopperDma = 0x0080;   // COPEN
    static constexpr u16 kCopperDanger = 0x0002;  // COPCON CDANG

    void reset();
    u16 read_word(u32 reg, const VideoNow& video);
    void write_word(u32 reg, u16 value);

    u16 dmacon() { return dmacon_.load(); }
    bool copper_dma_on() {
        const u16 needed = kDmaEnable | kCopperDma;
        return (dmacon() & needed) == needed;
    }
    u32 cop1lc() { return long_of(cop1lc_); }
    u32 cop2lc() { return long_of(cop2lc_); }
    u16 copcon() { return copcon_.load(); }
    u16 bplcon0() { return bplcon0_.load(); }
    u16 diwstrt() { return diwstrt_.load(); }
    u16 diwstop() { return diwstop_.load(); }
    u16 colour(u32 index) { return colours_[index % kColours].load(); }

private:
    // A location register as its high and low words, written one at a time.
    static u32 long_of(Relaxed<u16>* words) {
        return static_cast<u32>(words[0].load()) << 16 | words[1].load();
    }

    Relaxed<u16> dmacon_;
    Relaxed<u16> intena_;
    Relaxed<u16> intreq_;
    Relaxed<u16> adkcon_;
    Relaxed<u16> copcon_;
    Relaxed<u16> cop1lc_[2];
    Relaxed<u16> cop2lc_[2];
    Relaxed<u16> bplcon0_;
    Relaxed<u16> diwstrt_;
    Relaxed<u16> diwstop_;
    Relaxed<u16> colours_[kColours];
};

}
