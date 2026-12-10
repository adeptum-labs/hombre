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

#include "../m68k_cpu.hpp"
#include "../types.hpp"
#include "exec.hpp"

// mathieeesingbas.library written in C++. The single precision arithmetic is
// done on the binary32 bit patterns with integer code, as the kernel has no
// floating point. Being in the library list, it is opened instead of a
// mathieeesingbas.library in LIBS:.

namespace hombre {

namespace mathieeesingbas_lvo {
constexpr u32 IEEESPFix = 30;
constexpr u32 IEEESPFlt = 36;
constexpr u32 IEEESPCmp = 42;
constexpr u32 IEEESPTst = 48;
constexpr u32 IEEESPAbs = 54;
constexpr u32 IEEESPNeg = 60;
constexpr u32 IEEESPAdd = 66;
constexpr u32 IEEESPSub = 72;
constexpr u32 IEEESPMul = 78;
constexpr u32 IEEESPDiv = 84;
constexpr u32 IEEESPFloor = 90;
constexpr u32 IEEESPCeil = 96;
constexpr u32 Last = 96;
}

class MathIeeeSingBasLibrary {
public:
    // Makes mathieeesingbas.library and adds it to exec's library list. exec
    // must be initialised. False if exec runs out of memory or native ids.
    // helper: makes the library itself, no library function
    bool init(m68k::Machine& m, Exec& exec);

    // helper: gives the base
    u32 base() const { return base_; }

private:
    static constexpr u32 kVectors = mathieeesingbas_lvo::Last / 6;
    // struct MathIEEEBase: the 34 bytes of the Library node, 18 reserved
    // bytes and the two function pointers this library leaves null.
    static constexpr u32 kBaseBytes = 60;

    u32 base_ = 0;
    NativeVector vectors_[kVectors]{};
};

}
