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
#include "cpu.hpp"

// The frames the processor stacks for an exception, as RTE expects them.
//
// The 68000 stacks SR and pc, 6 bytes. The 68020 stacks those, 8 bytes, and
// adds the format and vector word `(format << 12) | vector * 4`; the vectors
// of division by zero, CHK and CHK2, TRAPV and TRAPcc, and trace take a
// format 2 frame, which also names the instruction, 12 bytes in all.
//
// The 68040 stacks the same, and for a floating-point exception that comes
// after its instruction, an FMOVE out of the registers, a format 3 frame: 12
// bytes, of which the last four are the operand's address. RTE takes besides
// these the frames other 68040s stack: the throwaway frame of format 1, the
// 16 bytes of format 4 and the 60 of an access error, format 7.

namespace hombre::m68k {

// Whether the 68020 and the 68040 stack a format 2 frame for the vector.
constexpr bool format2_vector(u32 vector) {
    return vector == 5 || vector == 6 || vector == 7 || vector == 9;
}

// Whether the vector is one of the floating-point exceptions, 48 (a branch
// on an unordered condition) to 54 (a signalling NaN).
constexpr bool float_vector(u32 vector) {
    return vector >= 48 && vector <= 54;
}

// A frame, big-endian from data[0], the byte at the lowest address.
struct ExceptionFrame {
    u32 bytes;
    u8 data[12];
};

// The frame the model stacks for the vector, whose pc is the one the
// processor stacks and, for a format 2 frame, insn_pc the instruction's. A
// floating-point exception whose pc is past the instruction takes a format 3
// frame, with the operand's address.
constexpr ExceptionFrame exception_frame(CpuModel model, u16 sr, u32 pc, u32 vector,
                                         u32 insn_pc, u32 operand = 0) {
    ExceptionFrame frame{6, {}};
    frame.data[0] = static_cast<u8>(sr >> 8);
    frame.data[1] = static_cast<u8>(sr);
    frame.data[2] = static_cast<u8>(pc >> 24);
    frame.data[3] = static_cast<u8>(pc >> 16);
    frame.data[4] = static_cast<u8>(pc >> 8);
    frame.data[5] = static_cast<u8>(pc);
    if (model == CpuModel::M68000) {
        return frame;
    }
    const u32 format = format2_vector(vector)                  ? 2
                       : float_vector(vector) && pc != insn_pc ? 3
                                                               : 0;
    const u16 word = static_cast<u16>((format << 12) | vector * 4);
    frame.data[6] = static_cast<u8>(word >> 8);
    frame.data[7] = static_cast<u8>(word);
    frame.bytes = 8;
    if (format != 0) {
        const u32 address = format == 2 ? insn_pc : operand;
        frame.data[8] = static_cast<u8>(address >> 24);
        frame.data[9] = static_cast<u8>(address >> 16);
        frame.data[10] = static_cast<u8>(address >> 8);
        frame.data[11] = static_cast<u8>(address);
        frame.bytes = 12;
    }
    return frame;
}

// The bytes RTE pops for a frame whose format and vector word is given, and 0
// for a format the model does not take: 8 for format 0 and 12 for format 2,
// and on a 68040 also 8 for the throwaway frame, format 1, which leaves
// another frame to pop, 12 for format 3, 16 for 4 and 60 for 7.
constexpr u32 frame_bytes_for_format(u16 format_vector, CpuModel model = CpuModel::M68020) {
    const bool is040 = model == CpuModel::M68040;
    switch (format_vector >> 12) {
    case 0: return 8;
    case 1: return is040 ? 8 : 0;
    case 2: return 12;
    case 3: return is040 ? 12 : 0;
    case 4: return is040 ? 16 : 0;
    case 7: return is040 ? 60 : 0;
    default: return 0;
    }
}

}
