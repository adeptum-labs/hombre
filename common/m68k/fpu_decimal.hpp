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

// Packed decimal, which a 68040 leaves to its support software: three longs
// with the signs of the mantissa and the exponent in bits 31 and 30 of the
// first, three digits of the exponent in its bits 27-16, and 17 digits of the
// mantissa from its lowest four bits on, the point after the first. The
// conversions are exact before the one rounding they end with.

namespace hombre::m68k::fpu {

// The number the longs hold, rounded to an extended one: INEX1 in status when
// that lost something.
Number from_decimal(const u32 longs[3], Rounding mode, u32& status);

// The number as packed decimal. k is the k-factor, -64 to 63: above 0 the
// digits of the mantissa, and otherwise how many come after the decimal point
// of the number written without an exponent. A k above 17 is taken as 17 and
// sets OPERR, and so does an exponent of four digits, whose highest goes to
// bits 15-12 of the first long.
void to_decimal(const Number& n, i32 k, Rounding mode, u32 longs[3], u32& status);

}
