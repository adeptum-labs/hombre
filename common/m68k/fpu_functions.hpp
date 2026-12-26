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

#include "fpu_float.hpp"

// The functions a 68040 leaves to its support software: the trigonometric,
// hyperbolic, exponential and logarithmic ones, and the constants of FMOVECR.

namespace hombre::m68k::fpu {

// In a command word each has the number here.
enum class Function : u8 {
    Sinh = 0x02,
    Lognp1 = 0x06,
    Etoxm1 = 0x08,
    Tanh = 0x09,
    Atan = 0x0A,
    Asin = 0x0C,
    Atanh = 0x0D,
    Sin = 0x0E,
    Tan = 0x0F,
    Etox = 0x10,
    Twotox = 0x11,
    Tentox = 0x12,
    Logn = 0x14,
    Log10 = 0x15,
    Log2 = 0x16,
    Cosh = 0x19,
    Acos = 0x1C,
    Cos = 0x1D
};

// What an operation comes to: a number to store as it is, when settled, or
// one still to be rounded.
struct Result {
    bool settled;
    Number number;
    Exact exact;
};

// The function of a value that is not a NaN; an argument it is not defined
// for sets OPERR, and one where it has a pole DZ, in status.
Result evaluate(Function f, const Number& x, u32& status);

struct SineCosine {
    Result sine;
    Result cosine;
};
SineCosine sine_and_cosine(const Number& x, u32& status);

// The constant at an offset in the unit's ROM, 0 where the manual names none.
Result rom_constant(u32 offset);

}
