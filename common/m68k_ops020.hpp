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

// The 68020's 32- and 64-bit multiply and divide, its bounds checks, its
// packed BCD conversions and its bit fields as pure functions of the operands
// and the CCR, for the translator and its tests. The ccr arguments and results
// are the low five bits of SR (X N Z V C).

namespace hombre::m68k {

// The bits of the CCR, which is the low five bits of SR.
constexpr u32 kCcrXBit = 0x10;
constexpr u32 kCcrNBit = 0x08;
constexpr u32 kCcrZBit = 0x04;
constexpr u32 kCcrVBit = 0x02;
constexpr u32 kCcrCBit = 0x01;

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

// The value with its low bits sign-extended to 64.
inline i64 signed_bits(u32 value, u32 bits) {
    const u32 shift = 64 - bits;
    return static_cast<i64>(static_cast<u64>(value) << shift) >> shift;
}

// A CHK2 or CMP2 result: whether the value lies outside the bounds, and the
// CCR the instruction sets.
struct Bounds {
    bool out;
    u32 ccr;
};

// CHK2 and CMP2 compare the register with the two bounds. An address register
// compares all 32 bits against bounds sign-extended to 32; a data register
// compares the low size bits. The value is in bounds when it lies no further
// above the lower one than the upper one does, which holds for a signed range
// and for an unsigned one alike, as the manual allows both. C is set when it
// is out of bounds, and Z when it equals one of them; N, V and X are kept.
inline Bounds check_bounds(u32 value, u32 lower, u32 upper, Size size, bool address, u32 ccr) {
    const u32 bits = size == Size::Byte ? 8 : (size == Size::Word ? 16 : 32);
    const u32 mask = address || bits == 32 ? ~0u : (1u << bits) - 1;
    if (address) {
        lower = static_cast<u32>(signed_bits(lower, bits));
        upper = static_cast<u32>(signed_bits(upper, bits));
    }
    lower &= mask;
    upper &= mask;
    value &= mask;
    const bool out = ((value - lower) & mask) > ((upper - lower) & mask);
    const bool zero = value == lower || value == upper;
    return Bounds{out, (ccr & ~(kCcrZBit | kCcrCBit)) | (zero ? kCcrZBit : 0) |
                           (out ? kCcrCBit : 0)};
}

// PACK: the two BCD digits of the low word made one byte.
inline u32 pack_bcd(u32 word, u32 adjust) {
    const u32 w = (word + adjust) & 0xFFFF;
    return ((w >> 4) & 0xF0) | (w & 0x0F);
}

// UNPK: the two BCD digits of the byte made one word.
inline u32 unpack_bcd(u32 byte, u32 adjust) {
    return ((((byte & 0xF0) << 4) | (byte & 0x0F)) + adjust) & 0xFFFF;
}

// The CCR of comparing destination with source, as CMP does: N Z V C of
// destination - source at the width, X kept.
inline u32 compare_ccr(u32 destination, u32 source, u32 bits, u32 ccr) {
    const u32 mask = bits == 32 ? 0xFFFFFFFFu : (1u << bits) - 1;
    const u32 sign = 1u << (bits - 1);
    const u32 d = destination & mask;
    const u32 s = source & mask;
    const u32 r = (d - s) & mask;
    return (ccr & kCcrXBit) | ((r & sign) != 0 ? kCcrNBit : 0) | (r == 0 ? kCcrZBit : 0) |
           (((d ^ s) & (d ^ r) & sign) != 0 ? kCcrVBit : 0) | (s > d ? kCcrCBit : 0);
}

// The bit field operation the opcode's bits 10-8 name.
enum class FieldOp : u8 { Tst, Extu, Chg, Exts, Clr, Ffo, Set, Ins };

inline FieldOp field_op_of(u16 opcode) {
    return static_cast<FieldOp>((opcode >> 8) & 7);
}

// A bit field operation on a data register: the register after the operation,
// what the extract and find-first operations put into their register, and the
// CCR.
struct FieldResult {
    u32 value;
    u32 result;
    u32 ccr;
};

// The mask of the width low bits; width is 1-32.
inline u32 bit_field_mask(u32 width) {
    return width == 32 ? 0xFFFFFFFFu : (1u << width) - 1;
}

// The position in the value of the field bit at index, counting the field's
// bits from its top and the value's from bit 31 to bit 0.
inline u32 register_field_bit(u32 offset, u32 index) {
    return 31 - ((offset + index) & 31);
}

// The width bits at the offset from the value's top, wrapping from bit 0 to
// bit 31.
inline u32 register_field(u32 value, u32 offset, u32 width) {
    u32 field = 0;
    for (u32 i = 0; i < width; ++i) {
        field = (field << 1) | ((value >> register_field_bit(offset, i)) & 1);
    }
    return field;
}

// The value with the width bits at the offset replaced by field's low bits.
inline u32 insert_register_field(u32 value, u32 offset, u32 width, u32 field) {
    for (u32 i = 0; i < width; ++i) {
        const u32 bit = 1u << register_field_bit(offset, i);
        if (((field >> (width - 1 - i)) & 1) != 0) {
            value |= bit;
        } else {
            value &= ~bit;
        }
    }
    return value;
}

// How many of the field's bits are zero from its top, or width when all are.
inline u32 field_leading_zeros(u32 field, u32 width) {
    u32 index = 0;
    while (index < width && ((field >> (width - 1 - index)) & 1) == 0) {
        ++index;
    }
    return index;
}

// The CCR a bit field operation leaves: X kept, V and C cleared, N the
// field's top bit and Z set when the field is zero.
inline u32 bit_field_ccr(u32 ccr, u32 field, u32 width) {
    return (ccr & kCcrXBit) | (((field >> (width - 1)) & 1) != 0 ? kCcrNBit : 0) |
           (field == 0 ? kCcrZBit : 0);
}

// A bit field operation on the register value. The offset counts from the
// top and is taken modulo 32; the field wraps from bit 0 to bit 31 and the
// width is 1-32. The changed operations use the field as it was before the
// operation for N and Z, BFINS the inserted value.
inline FieldResult field_in_register(FieldOp op, u32 value, u32 offset, u32 width, u32 insert,
                                     u32 ccr) {
    const u32 field = register_field(value, offset, width);
    FieldResult result{value, 0, bit_field_ccr(ccr, field, width)};
    switch (op) {
    case FieldOp::Extu:
    case FieldOp::Exts:
        result.result = op == FieldOp::Exts ? static_cast<u32>(signed_bits(field, width)) : field;
        break;
    case FieldOp::Ffo: result.result = offset + field_leading_zeros(field, width); break;
    case FieldOp::Chg: result.value = insert_register_field(value, offset, width, ~field); break;
    case FieldOp::Clr: result.value = insert_register_field(value, offset, width, 0); break;
    case FieldOp::Set: {
        result.value = insert_register_field(value, offset, width, bit_field_mask(width));
        break;
    }
    case FieldOp::Ins: {
        const u32 inserted = insert & bit_field_mask(width);
        result.value = insert_register_field(value, offset, width, inserted);
        result.ccr = bit_field_ccr(ccr, inserted, width);
        break;
    }
    case FieldOp::Tst: break;
    }
    return result;
}

// A bit field operation on memory: the window holds up to five bytes, the
// field's first byte in bits 39-32, and the field starts at bit (39 - bit)
// and runs towards the low bits without wrapping. offset is the full bit
// offset, for BFFFO's result.
struct FieldWindow {
    u64 window;
    u32 result;
    u32 ccr;
};

// The window bit of the field bit at index.
inline u32 window_field_bit(u32 bit, u32 index) {
    return 39 - bit - index;
}

// The width bits of the window that start at bit.
inline u32 window_field(u64 window, u32 bit, u32 width) {
    u32 field = 0;
    for (u32 i = 0; i < width; ++i) {
        field = (field << 1) | static_cast<u32>((window >> window_field_bit(bit, i)) & 1);
    }
    return field;
}

// The window with the width bits at bit replaced by field's low bits.
inline u64 insert_window_field(u64 window, u32 bit, u32 width, u32 field) {
    for (u32 i = 0; i < width; ++i) {
        const u64 at = u64{1} << window_field_bit(bit, i);
        if (((field >> (width - 1 - i)) & 1) != 0) {
            window |= at;
        } else {
            window &= ~at;
        }
    }
    return window;
}

inline FieldWindow field_in_memory(FieldOp op, u64 window, u32 bit, u32 width, u32 offset,
                                   u32 insert, u32 ccr) {
    const u32 field = window_field(window, bit, width);
    FieldWindow result{window, 0, bit_field_ccr(ccr, field, width)};
    switch (op) {
    case FieldOp::Extu:
    case FieldOp::Exts:
        result.result = op == FieldOp::Exts ? static_cast<u32>(signed_bits(field, width)) : field;
        break;
    case FieldOp::Ffo: result.result = offset + field_leading_zeros(field, width); break;
    case FieldOp::Chg: result.window = insert_window_field(window, bit, width, ~field); break;
    case FieldOp::Clr: result.window = insert_window_field(window, bit, width, 0); break;
    case FieldOp::Set: {
        result.window = insert_window_field(window, bit, width, bit_field_mask(width));
        break;
    }
    case FieldOp::Ins: {
        const u32 inserted = insert & bit_field_mask(width);
        result.window = insert_window_field(window, bit, width, inserted);
        result.ccr = bit_field_ccr(ccr, inserted, width);
        break;
    }
    case FieldOp::Tst: break;
    }
    return result;
}

}
