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

// The blitter's area-mode copy, from the registers at 0xDFF040. A write of
// BLTSIZE runs the whole blit at once over the chip memory the blitter is
// given: channels A, B and C fetch from their pointers, or from their data
// registers when disabled, the minterm combines them, and channel D writes
// the result. A and B are shifted with the bits of the previous word carried
// in, and A's first and last words take their masks, BLTADAT's too when A
// is disabled. A disabled B takes BLTBDAT as its write shifted it, by
// BLTCON1's shift then and with the word written before carried in. The
// modulos step the pointers to the next row, descending runs from the
// bottom right up, and a size of 0 means 64 words of 1024 lines. A fetch or
// a write outside the memory reads zero or reaches nothing, and every
// pointer still moves as the chips leave it.
//
// Line drawing and the fill modes of BLTCON1, IFE and EFE, are not done: a
// blit with either writes nothing.
// TODO: area fill and line mode.

namespace hombre {

class Blitter {
public:
    static constexpr u32 BLTCON0 = 0x040;
    static constexpr u32 BLTCON1 = 0x042;
    static constexpr u32 BLTAFWM = 0x044;
    static constexpr u32 BLTALWM = 0x046;
    static constexpr u32 BLTCPTH = 0x048;
    static constexpr u32 BLTCPTL = 0x04A;
    static constexpr u32 BLTBPTH = 0x04C;
    static constexpr u32 BLTBPTL = 0x04E;
    static constexpr u32 BLTAPTH = 0x050;
    static constexpr u32 BLTAPTL = 0x052;
    static constexpr u32 BLTDPTH = 0x054;
    static constexpr u32 BLTDPTL = 0x056;
    static constexpr u32 BLTSIZE = 0x058;
    static constexpr u32 BLTCMOD = 0x060;
    static constexpr u32 BLTBMOD = 0x062;
    static constexpr u32 BLTAMOD = 0x064;
    static constexpr u32 BLTDMOD = 0x066;
    static constexpr u32 BLTCDAT = 0x070;
    static constexpr u32 BLTBDAT = 0x072;
    static constexpr u32 BLTADAT = 0x074;

    void reset();
    // The chip memory the blits work on, from address 0.
    void set_memory(u8* base, u32 size);
    // Writes one of the registers; a BLTSIZE write of an area-mode blit
    // runs it and true says it did.
    bool write_word(u32 reg, u16 value);
    // Whether every result word of the last blit was zero, as DMACONR's
    // BZERO shows.
    bool zero() { return zero_.load() != 0; }
    // The address the pointer register of PTH reg, one of the BLTxPTH
    // constants, holds now.
    u32 pointer(u32 reg);

private:
    bool read_chip_word(u32 addr, u16& out) const;
    void write_chip_word(u32 addr, u16 value) const;
    void set_pointer(u32 reg, u32 addr);
    bool blit();

    Relaxed<u16> con0_;
    Relaxed<u16> con1_;
    Relaxed<u16> afwm_;
    Relaxed<u16> alwm_;
    // C, B, A and D pointers, high word first.
    Relaxed<u16> pointers_[4][2];
    Relaxed<u16> bltsize_;
    // C, B, A and D modulos.
    Relaxed<u16> modulos_[4];
    // C, B and A data registers, and B's as its write shifted it.
    Relaxed<u16> data_[3];
    Relaxed<u16> bhold_;
    Relaxed<u8> zero_;
    u8* base_;
    u32 size_;
};

}
