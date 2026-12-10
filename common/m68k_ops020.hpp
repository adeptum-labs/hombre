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

#include "m68k_decode.hpp"

// The 68020's 32- and 64-bit multiply and divide as pure functions of the
// operands and the CCR, for the translator and its tests. The ccr arguments
// and results are the low five bits of SR (X N Z V C).

namespace hombre::m68k {

// The bits of the CCR, which is the low five bits of SR.
constexpr u32 kCcrXBit = 0x10;
constexpr u32 kCcrNBit = 0x08;
constexpr u32 kCcrZBit = 0x04;
constexpr u32 kCcrVBit = 0x02;

// A MULL result: the two halves of the product and the CCR the instruction
// sets. Only the wide form writes the high half.
struct MulLong {
    u32 low;
    u32 high;
    u32 ccr;
};

// The product of a MULL. X is kept and C is cleared.
//
// N is bit 63 of the product and Z tests all 64 bits, for the 32-bit form
// too, as a 68020 in FS-UAE sets them: an unsigned product with bit 31 set
// leaves N clear. The 32-bit form returns the low half and sets V where the
// product does not fit in it; the wide form returns both halves, V clear.
inline MulLong mul_long(u32 multiplicand, u32 multiplier, bool is_signed, bool wide, u32 ccr) {
    const u64 product =
        is_signed ? static_cast<u64>(static_cast<i64>(static_cast<i32>(multiplicand)) *
                                     static_cast<i64>(static_cast<i32>(multiplier)))
                  : static_cast<u64>(multiplicand) * multiplier;
    const u32 low = static_cast<u32>(product);
    const u32 high = static_cast<u32>(product >> 32);
    // What the high half would be if the low one held the whole product.
    const u32 extension = is_signed && (low >> 31) != 0 ? ~0u : 0u;
    const u32 ccr_out = (ccr & kCcrXBit) | ((product >> 63) != 0 ? kCcrNBit : 0) |
                        (product == 0 ? kCcrZBit : 0) |
                        (!wide && high != extension ? kCcrVBit : 0);
    return MulLong{low, wide ? high : 0, ccr_out};
}

// A DIVL result. zero and overflow end the instruction without a result;
// the registers keep what they had and the quotient and remainder are 0.
struct DivLong {
    bool zero;
    bool overflow;
    u32 quotient;
    u32 remainder;
    u32 ccr;
};

// The quotient and remainder of a DIVL. The dividend is low for the 32-bit
// form and high:low for the wide form. Both truncate toward zero, and the
// remainder takes the dividend's sign.
//
// A zero divisor sets only X. An overflow, a quotient too large for 32 bits,
// keeps X, N and Z and sets V with C cleared. Otherwise N and Z come from the
// quotient and V and C are cleared.
inline DivLong div_long(u32 divisor, u32 low, u32 high, bool is_signed, bool wide, u32 ccr) {
    const u32 x = ccr & kCcrXBit;
    if (divisor == 0) {
        return DivLong{true, false, 0, 0, x};
    }
    u32 quotient;
    u32 remainder;
    bool overflow;
    if (is_signed) {
        const i64 dividend = wide ? static_cast<i64>((static_cast<u64>(high) << 32) | low)
                                  : static_cast<i64>(static_cast<i32>(low));
        const i64 signed_divisor = static_cast<i32>(divisor);
        const bool negative = (dividend < 0) != (signed_divisor < 0);
        // Divide the magnitudes so that the largest quotient cannot overflow.
        const u64 magnitude = dividend < 0 ? ~static_cast<u64>(dividend) + 1
                                           : static_cast<u64>(dividend);
        const u64 divisor_magnitude = signed_divisor < 0
                                          ? ~static_cast<u64>(signed_divisor) + 1
                                          : static_cast<u64>(signed_divisor);
        const u64 magnitude_quotient = magnitude / divisor_magnitude;
        const u64 magnitude_remainder = magnitude % divisor_magnitude;
        overflow = negative ? magnitude_quotient > 0x80000000ull
                            : magnitude_quotient > 0x7FFFFFFFull;
        quotient = negative ? 0u - static_cast<u32>(magnitude_quotient)
                            : static_cast<u32>(magnitude_quotient);
        remainder = dividend < 0 ? 0u - static_cast<u32>(magnitude_remainder)
                                 : static_cast<u32>(magnitude_remainder);
    } else {
        const u64 dividend = wide ? (static_cast<u64>(high) << 32) | low : low;
        const u64 unsigned_divisor = divisor;
        const u64 wide_quotient = dividend / unsigned_divisor;
        overflow = wide_quotient > 0xFFFFFFFFull;
        quotient = static_cast<u32>(wide_quotient);
        remainder = static_cast<u32>(dividend % unsigned_divisor);
    }
    if (overflow) {
        const u32 kept = ccr & (kCcrXBit | kCcrNBit | kCcrZBit);
        return DivLong{false, true, 0, 0, kept | kCcrVBit};
    }
    const u32 ccr_out = x | ((quotient & 0x80000000u) != 0 ? kCcrNBit : 0) |
                        (quotient == 0 ? kCcrZBit : 0);
    return DivLong{false, false, quotient, remainder, ccr_out};
}

}
