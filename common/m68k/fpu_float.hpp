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

// The numbers of the 68040's floating-point unit, worked on with integers:
// its formats, its rounding, and the operations it has in hardware.
//
// No host floating-point state is used, so none is there to be saved when a
// task, an interrupt or another processor comes in between. It also keeps to
// what a 68k means by a number, which is not all as an x87 has it: an
// extended number with exponent 0 is worth 2 to the -16383 and may have its
// integer bit set, one with the integer bit clear is a number whatever its
// exponent, and rounding to single or double precision also bounds the
// exponent.
//
// An operation takes a Number, whose mantissa has its integer bit set, and
// gives an Exact: 128 bits of the result, the lowest of which is also set if
// anything was lost below it. round() then makes the number the unit stores.

namespace hombre::m68k::fpu {

using u128 = unsigned __int128;

// The exception status byte of FPSR, bits 15-8, in FPSR's own place.
constexpr u32 kBsun = 0x8000;
constexpr u32 kSnan = 0x4000;
constexpr u32 kOperr = 0x2000;
constexpr u32 kOvfl = 0x1000;
constexpr u32 kUnfl = 0x0800;
constexpr u32 kDz = 0x0400;
constexpr u32 kInex2 = 0x0200;
constexpr u32 kInex1 = 0x0100;

enum class Kind : u8 { Zero, Finite, Infinity, Nan };

// A value: for a finite one mantissa * 2^(exponent - 63) with bit 63 of the
// mantissa set, for a NaN its mantissa as it is in the register.
struct Number {
    Kind kind;
    bool negative;
    i32 exponent;
    u64 mantissa;
};

// high:low * 2^(exponent - 127), with bit 127 set unless it is zero.
struct Exact {
    bool negative;
    i32 exponent;
    u128 mantissa;
};

enum class Rounding : u8 { Nearest, Zero, Down, Up };

// What a result is rounded to: how many bits its mantissa has and the
// exponents of the smallest and the largest normal number.
struct Precision {
    u32 bits;
    i32 least;
    i32 most;
};

constexpr Precision kExtended{64, -16383, 16383};
constexpr Precision kDouble{53, -1022, 1023};
constexpr Precision kSingle{24, -126, 127};
// FSGLMUL and FSGLDIV: a single's mantissa with an extended's exponent.
constexpr Precision kSingleMantissa{24, -16383, 16383};

constexpr u64 kIntegerBit = u64{1} << 63;
constexpr u64 kQuietBit = u64{1} << 62;

constexpr Number zero(bool negative) {
    return Number{Kind::Zero, negative, 0, 0};
}
constexpr Number infinity(bool negative) {
    return Number{Kind::Infinity, negative, 0, 0};
}
// The NaN the unit makes itself.
constexpr Number made_nan() {
    return Number{Kind::Nan, false, 0, ~u64{0}};
}

constexpr bool signalling(const Number& n) {
    return n.kind == Kind::Nan && (n.mantissa & kQuietBit) == 0;
}

constexpr u32 leading_zeros(u64 v) {
    return v == 0 ? 64 : static_cast<u32>(__builtin_clzll(v));
}
constexpr u32 leading_zeros(u128 v) {
    const u64 high = static_cast<u64>(v >> 64);
    return high != 0 ? leading_zeros(high) : 64 + leading_zeros(static_cast<u64>(v));
}

// v shifted right, with the lowest bit set if a bit was lost.
constexpr u128 shift_right_jam(u128 v, u32 count) {
    if (count == 0) {
        return v;
    }
    if (count > 127) {
        return v != 0 ? 1 : 0;
    }
    return v >> count | ((v << (128 - count)) != 0 ? 1 : 0);
}

// A finite value from any mantissa but 0, normalized.
constexpr Number finite(bool negative, i32 exponent, u64 mantissa) {
    const u32 shift = leading_zeros(mantissa);
    return Number{Kind::Finite, negative, exponent - static_cast<i32>(shift), mantissa << shift};
}

constexpr Exact exact(bool negative, i32 exponent, u128 mantissa) {
    if (mantissa == 0) {
        return Exact{negative, 0, 0};
    }
    const u32 shift = leading_zeros(mantissa);
    return Exact{negative, exponent - static_cast<i32>(shift), mantissa << shift};
}
constexpr Exact exact(const Number& n) {
    return Exact{n.negative, n.exponent, static_cast<u128>(n.mantissa) << 64};
}

// --- the formats -------------------------------------------------------

constexpr Number from_register(const FpuRegister& r) {
    const bool negative = (r.word[0] & 0x80000000) != 0;
    const u32 exponent = (r.word[0] >> 16) & 0x7FFF;
    const u64 mantissa = static_cast<u64>(r.word[1]) << 32 | r.word[2];
    if (exponent == 0x7FFF) {
        return (mantissa & ~kIntegerBit) == 0 ? infinity(negative)
                                              : Number{Kind::Nan, negative, 0, mantissa};
    }
    if (mantissa == 0) {
        return zero(negative);
    }
    return finite(negative, static_cast<i32>(exponent) - 16383, mantissa);
}

// A finite value is in the range of an extended number, as round() leaves it.
constexpr FpuRegister to_register(const Number& n) {
    u32 exponent = 0;
    u64 mantissa = 0;
    switch (n.kind) {
    case Kind::Zero: break;
    case Kind::Finite:
        mantissa = n.mantissa;
        if (n.exponent < -16383) {
            mantissa >>= -16383 - n.exponent;
        } else {
            exponent = static_cast<u32>(n.exponent + 16383);
        }
        break;
    case Kind::Infinity: exponent = 0x7FFF; break;
    case Kind::Nan:
        exponent = 0x7FFF;
        mantissa = n.mantissa;
        break;
    }
    return FpuRegister{{(n.negative ? 0x80000000u : 0u) | exponent << 16,
                        static_cast<u32>(mantissa >> 32), static_cast<u32>(mantissa)}};
}

constexpr Number from_integer(i32 value) {
    if (value == 0) {
        return zero(false);
    }
    const u32 size = value < 0 ? 0u - static_cast<u32>(value) : static_cast<u32>(value);
    return finite(value < 0, 63, size);
}

// An IEEE number with the bits of its fraction and the largest value of its
// exponent field given.
constexpr Number from_ieee(bool negative, u32 exponent, u64 fraction, u32 fraction_bits,
                           u32 most) {
    const u64 mantissa = fraction << (63 - fraction_bits);
    if (exponent == most) {
        return fraction == 0 ? infinity(negative)
                             : Number{Kind::Nan, negative, 0, mantissa | kIntegerBit};
    }
    const i32 bias = static_cast<i32>(most >> 1);
    if (exponent == 0) {
        return fraction == 0 ? zero(negative) : finite(negative, 1 - bias, mantissa);
    }
    return Number{Kind::Finite, negative, static_cast<i32>(exponent) - bias,
                  mantissa | kIntegerBit};
}

constexpr Number from_single(u32 bits) {
    return from_ieee((bits >> 31) != 0, (bits >> 23) & 0xFF, bits & 0x7FFFFF, 23, 0xFF);
}
constexpr Number from_double(u64 bits) {
    return from_ieee((bits >> 63) != 0, static_cast<u32>(bits >> 52) & 0x7FF,
                     bits & 0xFFFFFFFFFFFFF, 52, 0x7FF);
}

// A number rounded to the format's precision, a NaN cut to its size.
constexpr u64 to_ieee(const Number& n, const Precision& p, u32 most) {
    const u32 fraction_bits = p.bits - 1;
    u64 exponent = 0;
    u64 mantissa = 0;
    switch (n.kind) {
    case Kind::Zero: break;
    case Kind::Finite:
        mantissa = n.mantissa;
        if (n.exponent < p.least) {
            mantissa >>= p.least - n.exponent;
        } else {
            exponent = static_cast<u64>(n.exponent + p.most);
        }
        break;
    case Kind::Infinity: exponent = most; break;
    case Kind::Nan:
        exponent = most;
        mantissa = n.mantissa;
        break;
    }
    const u64 fraction = (mantissa & ~kIntegerBit) >> (63 - fraction_bits);
    return static_cast<u64>(n.negative) << (p.bits == 24 ? 31 : 63) |
           exponent << fraction_bits | fraction;
}
constexpr u32 to_single(const Number& n) {
    return static_cast<u32>(to_ieee(n, kSingle, 0xFF));
}
constexpr u64 to_double(const Number& n) {
    return to_ieee(n, kDouble, 0x7FF);
}

// --- rounding ----------------------------------------------------------

// Whether a value goes to the next one away from zero, given that half of a
// unit in the last place and anything below that half were cut off it.
constexpr bool rounds_up(Rounding mode, bool negative, bool odd, bool half, bool below) {
    switch (mode) {
    case Rounding::Nearest: return half && (below || odd);
    case Rounding::Zero: return false;
    case Rounding::Down: return negative && (half || below);
    case Rounding::Up: return !negative && (half || below);
    }
    return false;
}

// The number the unit stores for an exact result, and the exceptions that
// come with it: inexact, underflow for a result below the smallest normal
// number whether or not it is exact, and overflow.
constexpr Number round(const Exact& e, const Precision& p, Rounding mode, u32& status) {
    if (e.mantissa == 0) {
        return zero(e.negative);
    }
    i32 exponent = e.exponent;
    u128 mantissa = e.mantissa;
    if (exponent < p.least) {
        status |= kUnfl;
        mantissa = shift_right_jam(mantissa, static_cast<u32>(p.least - exponent));
        exponent = p.least;
    }
    const u32 cut = 128 - p.bits;
    const u128 rest = mantissa << p.bits;
    u64 kept = static_cast<u64>(mantissa >> cut);
    if (rest != 0) {
        status |= kInex2;
        const u128 half = u128{1} << 127;
        if (rounds_up(mode, e.negative, (kept & 1) != 0, (rest & half) != 0,
                      (rest & ~half) != 0)) {
            ++kept;
            if (p.bits == 64 ? kept == 0 : kept >> p.bits != 0) {
                kept = u64{1} << (p.bits - 1);
                ++exponent;
            }
        }
    }
    if (kept == 0) {
        return zero(e.negative);
    }
    if (exponent > p.most) {
        status |= kOvfl;
        const bool to_infinity = mode == Rounding::Nearest ||
                                 (mode == Rounding::Down && e.negative) ||
                                 (mode == Rounding::Up && !e.negative);
        return to_infinity ? infinity(e.negative)
                           : Number{Kind::Finite, e.negative, p.most, ~u64{0} << (64 - p.bits)};
    }
    return finite(e.negative, exponent, kept << (64 - p.bits));
}

// A value as an integer, rounded; the magnitude is capped at 2^63.
constexpr u64 round_to_integer(const Number& n, Rounding mode, u32& status) {
    if (n.kind != Kind::Finite) {
        return 0;
    }
    if (n.exponent >= 63) {
        return u64{1} << 63;
    }
    const u128 fixed = shift_right_jam(static_cast<u128>(n.mantissa) << 64,
                                       static_cast<u32>(63 - n.exponent));
    const u64 whole = static_cast<u64>(fixed >> 64);
    const u64 rest = static_cast<u64>(fixed);
    if (rest != 0) {
        status |= kInex2;
    }
    return whole + (rounds_up(mode, n.negative, (whole & 1) != 0, (rest & kIntegerBit) != 0,
                              (rest & ~kIntegerBit) != 0)
                        ? 1
                        : 0);
}

// --- the operations, on finite numbers ---------------------------------

// The sum; an exact zero is negative only when rounding down.
constexpr Exact add(const Number& a, const Number& b, Rounding mode) {
    const bool a_first =
        a.exponent > b.exponent || (a.exponent == b.exponent && a.mantissa >= b.mantissa);
    const Number& big = a_first ? a : b;
    const Number& small = a_first ? b : a;
    const u128 x = static_cast<u128>(big.mantissa) << 63;
    const u128 y = shift_right_jam(static_cast<u128>(small.mantissa) << 63,
                                   static_cast<u32>(big.exponent - small.exponent));
    if (big.negative == small.negative) {
        return exact(big.negative, big.exponent + 1, x + y);
    }
    const u128 difference = x - y;
    return difference == 0 ? Exact{mode == Rounding::Down, 0, 0}
                           : exact(big.negative, big.exponent + 1, difference);
}

constexpr Exact multiply(const Number& a, const Number& b) {
    return exact(a.negative != b.negative, a.exponent + b.exponent + 1,
                 static_cast<u128>(a.mantissa) * b.mantissa);
}

// high:low divided by divisor, which is above high; the remainder goes to
// rest. The processor's own divide, as the compiler would call for a routine.
inline u64 divide_wide(u64 high, u64 low, u64 divisor, u64& rest) {
    u64 quotient = 0;
    __asm__("divq %4" : "=a"(quotient), "=d"(rest) : "a"(low), "d"(high), "r"(divisor) : "cc");
    return quotient;
}

inline Exact divide(const Number& a, const Number& b) {
    u64 rest = 0;
    const u64 high = divide_wide(a.mantissa >> 1, a.mantissa << 63, b.mantissa, rest);
    const u64 low = divide_wide(rest, 0, b.mantissa, rest);
    return exact(a.negative != b.negative, a.exponent - b.exponent,
                 static_cast<u128>(high) << 64 | low | (rest != 0 ? 1 : 0));
}

// The square root of a positive number, a bit at a time.
constexpr Exact square_root(const Number& n) {
    // An even exponent, so that it halves: the value is in [1, 4).
    const bool odd = (n.exponent & 1) != 0;
    // The two bits at the top of what is left go into the remainder with
    // each bit of the root.
    u128 left = static_cast<u128>(n.mantissa) << (odd ? 64 : 63);
    u128 rest = 0;
    u128 root = 0;
    constexpr u32 kBits = 70;
    for (u32 i = 0; i < kBits; ++i) {
        rest = rest << 2 | static_cast<u32>(left >> 126);
        left <<= 2;
        const u128 trial = root << 2 | 1;
        root <<= 1;
        if (rest >= trial) {
            rest -= trial;
            root |= 1;
        }
    }
    return exact(false, (n.exponent - (odd ? 1 : 0)) / 2,
                 root << (128 - kBits) | (rest != 0 || left != 0 ? 1 : 0));
}

// What FMOD and FREM leave of a after taking b from it a whole number of
// times, with the low bits of that number and its sign in quotient, as FPSR's
// quotient byte has them. to_nearest is FREM's, which goes to the nearest
// whole number and may leave a rest of the other sign.
inline Number remainder(const Number& a, const Number& b, bool to_nearest, u32& quotient) {
    const u32 sign = a.negative != b.negative ? 0x80u : 0u;
    const i32 difference = a.exponent - b.exponent;
    u64 times = 0;
    // Both in units of 2^(b.exponent - 64), so that half of b is whole.
    u64 rest = a.mantissa;
    if (difference < -1 || (difference == -1 && !to_nearest)) {
        quotient = sign;
        return a;
    }
    if (difference >= 0) {
        if (rest >= b.mantissa) {
            rest -= b.mantissa;
            times = 1;
        }
        for (u32 left = static_cast<u32>(difference); left != 0;) {
            const u32 step = left < 63 ? left : 63;
            const u64 part =
                divide_wide(rest >> (64 - step), rest << step, b.mantissa, rest);
            times = times << step | part;
            left -= step;
        }
    }
    bool negative = a.negative;
    i32 exponent = b.exponent;
    if (to_nearest) {
        // Twice the rest against b; for a a power of two below b the rest is
        // a itself, which is half of that.
        const u128 twice = difference < 0 ? static_cast<u128>(rest) : static_cast<u128>(rest) << 1;
        if (twice > b.mantissa || (twice == b.mantissa && (times & 1) != 0)) {
            ++times;
            negative = !negative;
            if (difference < 0) {
                // b - a/2 in units of half: 2b - a, which fits as a > b.
                const u128 gap = (static_cast<u128>(b.mantissa) << 1) - rest;
                quotient = sign | static_cast<u32>(times & 0x7F);
                const Exact e = exact(negative, exponent - 1 + 64, gap);
                return Number{Kind::Finite, negative, e.exponent,
                              static_cast<u64>(e.mantissa >> 64)};
            }
            rest = b.mantissa - rest;
        } else if (difference < 0) {
            quotient = sign;
            return a;
        }
    }
    quotient = sign | static_cast<u32>(times & 0x7F);
    return rest == 0 ? zero(a.negative) : finite(negative, exponent, rest);
}

}
