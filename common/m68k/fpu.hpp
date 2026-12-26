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

#include "cpu.hpp"
#include "decode.hpp"

// The floating-point unit of a 68040 with the instructions its support
// software adds, on the FpuState of a CpuState. The translator moves the
// operands between memory and an array of longs, in memory's order; what is
// here reads and writes no guest memory and uses no host floating point.
//
// An instruction with a result in a register leaves the exception it causes
// in FpuState::pending, for the instructions after it to take first. One that
// stores to memory or a data register takes it at once.

namespace hombre::m68k::fpu {

// The bits FPCR and FPSR have.
constexpr u32 kFpcrBits = 0x0000FFF0;
constexpr u32 kFpsrBits = 0x0FFFFFF8;

// Leaves the null state, if the unit is in it: the registers become NaNs.
void start(FpuState& f);

// Does what an FOP does with the command word, for the instruction at pc.
// operand is the source where it comes from the effective address.
void operate(FpuState& f, u32 command, const u32* operand, u32 pc);

// Converts the register an FSTORE names into operand, for the instruction at
// pc: a byte or word is in the low bits of the first long. k is the k-factor
// of packed decimal.
void store(FpuState& f, u32 command, u32 k, u32* operand, u32 pc);

// What a conditional instruction comes to: Unordered when it takes the
// exception for that instead (vector 48).
enum class Condition : u32 { False, True, Unordered };
Condition condition(FpuState& f, u32 predicate, u32 pc);

// The longs of the frames there are besides one of a single long: for an
// instruction with an exception, and for one of the write-back stage, which a
// 68040 stores too and this unit only takes back.
constexpr u32 kFrameLongs = 13;
constexpr u32 kBusyLongs = 25;

// The frame FSAVE stores, into longs, and how many there are of it: 1 or
// kFrameLongs.
// What was pending goes with it.
u32 save(FpuState& f, u32* longs);

// How many longs a frame that starts with this one has, 0 for one that is not
// a 68040's.
u32 frame_longs(u32 first);
// Takes the state from the longs of such a frame.
void restore(FpuState& f, const u32* longs);

}
