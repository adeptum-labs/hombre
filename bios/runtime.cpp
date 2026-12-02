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


// The 64-bit division helpers a 32-bit build calls for u64 / and %. There
// is no 32-bit libgcc to take them from.

#include "../common/types.hpp"

using hombre::u64;

extern "C" {

u64 __udivmoddi4(u64 dividend, u64 divisor, u64* remainder) {
    u64 quotient = 0;
    u64 rest = 0;
    if (divisor == 0) {
        // Division by zero has no answer; stop the way the hardware would.
        __builtin_trap();
    }
    for (int bit = 63; bit >= 0; --bit) {
        rest = rest << 1 | (dividend >> bit & 1);
        if (rest >= divisor) {
            rest -= divisor;
            quotient |= u64{1} << bit;
        }
    }
    if (remainder != nullptr) {
        *remainder = rest;
    }
    return quotient;
}

u64 __udivdi3(u64 dividend, u64 divisor) {
    return __udivmoddi4(dividend, divisor, nullptr);
}

u64 __umoddi3(u64 dividend, u64 divisor) {
    u64 remainder = 0;
    __udivmoddi4(dividend, divisor, &remainder);
    return remainder;
}

}
