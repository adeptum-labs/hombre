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

#include "../version.hpp"
#include "mathieeesingbas_library.hpp"

namespace hombre {

using m68k::Machine;

namespace {

constexpr char kName[] = "mathieeesingbas.library";

constexpr u32 kSignBit = 0x80000000u;
constexpr u32 kExponentMask = 0x7F800000u;
constexpr u32 kFractionMask = 0x007FFFFFu;
constexpr u32 kQuietNaN = 0x7FC00000u;
constexpr u32 kInfinity = 0x7F800000u;
constexpr u32 kImplicitBit = 0x800000u;
constexpr i32 kMantissaBits = 23;
constexpr i32 kBias = 127;
constexpr i32 kMaxExponent = 127;
constexpr i32 kMinExponent = -126;
constexpr i32 kSubnormalExponent = -149;
// Two guard bits keep the bits the alignment of an addition discards; only a
// smaller operand three or more exponents down loses any, and it cannot cancel
// the larger one, so what is lost stays a sticky bit.
constexpr i32 kGuardBits = 2;

bool is_nan(u32 bits) {
    return (bits & kExponentMask) == kExponentMask && (bits & kFractionMask) != 0;
}

bool is_infinity(u32 bits) { return (bits & 0x7FFFFFFFu) == kInfinity; }

bool is_zero(u32 bits) { return (bits & 0x7FFFFFFFu) == 0; }

bool sign_of(u32 bits) { return (bits & kSignBit) != 0; }

// A finite operand as value = (-1)^sign * significand * 2^exponent, exactly.
struct Value {
    bool sign;
    u32 significand;
    i32 exponent;
};

Value unpack(u32 bits) {
    const u32 field = (bits >> kMantissaBits) & 0xFFu;
    const u32 fraction = bits & kFractionMask;
    if (field == 0) {
        return {sign_of(bits), fraction, kSubnormalExponent};
    }
    return {sign_of(bits), fraction | kImplicitBit,
            static_cast<i32>(field) - kBias - kMantissaBits};
}

i32 top_bit(u64 value) { return 63 - static_cast<i32>(__builtin_clzll(value)); }

// The same value with the significand's top bit where a normal number has it.
Value normalised(Value v) {
    const i32 up = kMantissaBits - top_bit(v.significand);
    return {v.sign, v.significand << static_cast<u32>(up), v.exponent - up};
}

u32 round_pack(bool sign, u64 significand, i32 exponent, bool sticky) {
    const u32 sign_bit = sign ? kSignBit : 0;
    if (significand == 0) {
        return sign_bit;  // underflow keeps the sign of what it came from
    }
    const i32 lead = exponent + top_bit(significand);
    if (lead > kMaxExponent) {
        return sign_bit | kInfinity;
    }
    const i32 lowest = lead > kMinExponent ? lead - kMantissaBits : kSubnormalExponent;
    const i32 shift = lowest - exponent;
    u64 mantissa = significand;
    if (shift > 0) {
        u64 quotient = 0;
        bool round_bit = false;
        bool rest = sticky;
        if (shift < 64) {
            const u32 by = static_cast<u32>(shift);
            quotient = significand >> by;
            round_bit = ((significand >> (by - 1)) & 1) != 0;
            rest = rest || (significand & ((u64(1) << (by - 1)) - 1)) != 0;
        } else if (shift == 64) {
            round_bit = (significand >> 63) != 0;
            rest = rest || (significand & 0x7FFFFFFFFFFFFFFFull) != 0;
        } else {
            rest = true;
        }
        mantissa = quotient + (round_bit && (rest || (quotient & 1) != 0) ? 1u : 0u);
    } else if (shift < 0) {
        mantissa = significand << static_cast<u32>(-shift);
    }
    if (mantissa == 0) {
        return sign_bit;
    }
    if (mantissa >= kImplicitBit) {
        u32 field = static_cast<u32>(lowest + kMantissaBits + kBias);
        if (mantissa == (u64(kImplicitBit) << 1)) {
            mantissa = kImplicitBit;
            ++field;
        }
        if (field >= 0xFFu) {
            return sign_bit | kInfinity;
        }
        return sign_bit | (field << kMantissaBits) | (static_cast<u32>(mantissa) & kFractionMask);
    }
    return sign_bit | static_cast<u32>(mantissa);
}

// An operand's significand at the units 2^(exponent - kGuardBits), with the
// bits below them folded into sticky.
struct Aligned {
    u64 value;
    bool sticky;
};

Aligned align(const Value& v, i32 exponent) {
    const i32 shift = v.exponent - exponent + kGuardBits;
    if (shift >= 0) {
        return {u64(v.significand) << static_cast<u32>(shift), false};
    }
    const u32 right = static_cast<u32>(-shift);
    if (right >= 64) {
        return {0, v.significand != 0};
    }
    const u64 lost = u64(v.significand) & ((u64(1) << right) - 1);
    return {u64(v.significand) >> right, lost != 0};
}

u32 add_finite(u32 a_bits, u32 b_bits) {
    const Value a = unpack(a_bits);
    const Value b = unpack(b_bits);
    if (a.significand == 0 && b.significand == 0) {
        return a.sign == b.sign ? (a.sign ? kSignBit : 0u) : 0u;
    }
    if (a.significand == 0) {
        return b_bits;
    }
    if (b.significand == 0) {
        return a_bits;
    }
    const i32 exponent = a.exponent > b.exponent ? a.exponent : b.exponent;
    const Aligned sa = align(a, exponent);
    const Aligned sb = align(b, exponent);
    const i32 scale = exponent - kGuardBits;
    if (a.sign == b.sign) {
        return round_pack(a.sign, sa.value + sb.value, scale, sa.sticky || sb.sticky);
    }
    const bool a_bigger =
        sa.value > sb.value || (sa.value == sb.value && sa.sticky && !sb.sticky);
    const Aligned& big = a_bigger ? sa : sb;
    const Aligned& small = a_bigger ? sb : sa;
    u64 difference = big.value - small.value;
    if (small.sticky) {
        --difference;  // the subtrahend reaches below its last kept bit
    }
    if (difference == 0 && !small.sticky) {
        return 0;
    }
    return round_pack(a_bigger ? a.sign : b.sign, difference, scale, small.sticky);
}

u32 add_floats(u32 a, u32 b) {
    if (is_nan(a) || is_nan(b)) {
        return kQuietNaN;
    }
    if (is_infinity(a)) {
        return is_infinity(b) && sign_of(a) != sign_of(b) ? kQuietNaN : a;
    }
    if (is_infinity(b)) {
        return b;
    }
    return add_finite(a, b);
}

u32 mul_floats(u32 a, u32 b) {
    if (is_nan(a) || is_nan(b)) {
        return kQuietNaN;
    }
    const bool sign = sign_of(a) != sign_of(b);
    const u32 sign_bit = sign ? kSignBit : 0;
    if (is_infinity(a) || is_infinity(b)) {
        return is_zero(a) || is_zero(b) ? kQuietNaN : sign_bit | kInfinity;
    }
    const Value x = unpack(a);
    const Value y = unpack(b);
    if (x.significand == 0 || y.significand == 0) {
        return sign_bit;
    }
    return round_pack(sign, u64(x.significand) * y.significand, x.exponent + y.exponent, false);
}

u32 div_floats(u32 a, u32 b) {
    if (is_nan(a) || is_nan(b)) {
        return kQuietNaN;
    }
    const bool sign = sign_of(a) != sign_of(b);
    const u32 sign_bit = sign ? kSignBit : 0;
    if (is_infinity(a)) {
        return is_infinity(b) ? kQuietNaN : sign_bit | kInfinity;
    }
    if (is_infinity(b)) {
        return sign_bit;
    }
    const Value x = unpack(a);
    const Value y = unpack(b);
    if (y.significand == 0) {
        return x.significand == 0 ? kQuietNaN : sign_bit | kInfinity;
    }
    if (x.significand == 0) {
        return sign_bit;
    }
    // A subnormal's significand is short and would leave the quotient with
    // too few bits to round.
    const Value n = normalised(x);
    const Value d = normalised(y);
    const u64 numerator = u64(n.significand) << 32;
    const u64 quotient = numerator / d.significand;
    const bool sticky = numerator % d.significand != 0;
    return round_pack(sign, quotient, n.exponent - d.exponent - 32, sticky);
}

u32 fix_to_int(u32 bits) {
    if (is_nan(bits)) {
        return 0x7FFFFFFFu;
    }
    const bool negative = sign_of(bits);
    if (is_infinity(bits)) {
        return negative ? 0x80000000u : 0x7FFFFFFFu;
    }
    const Value v = unpack(bits);
    u64 magnitude = 0;
    if (v.significand != 0 && v.exponent >= 0) {
        magnitude = v.exponent > 31 ? (u64(1) << 32) : u64(v.significand) << v.exponent;
    } else if (v.significand != 0 && v.exponent > -64) {
        magnitude = u64(v.significand) >> static_cast<u32>(-v.exponent);
    }
    const u64 limit = negative ? 0x80000000ull : 0x7FFFFFFFull;
    if (magnitude > limit) {
        return negative ? 0x80000000u : 0x7FFFFFFFu;
    }
    const u32 value = static_cast<u32>(magnitude);
    return negative ? 0u - value : value;
}

u32 int_to_float(u32 bits) {
    const bool negative = sign_of(bits);
    const u32 magnitude = negative ? 0u - bits : bits;
    if (magnitude == 0) {
        return 0;
    }
    return round_pack(negative, magnitude, 0, false);
}

u32 floor_or_ceil(u32 bits, bool ceil) {
    if (is_nan(bits)) {
        return kQuietNaN;
    }
    const Value v = unpack(bits);
    if (v.significand == 0 || v.exponent >= 0) {
        return bits;  // zero, infinity, or integral already
    }
    const u32 right = static_cast<u32>(-v.exponent);
    const u64 mask = right >= 64 ? ~u64(0) : (u64(1) << right) - 1;
    const u64 integer = right >= 64 ? 0 : u64(v.significand) >> right;
    const bool fraction = (u64(v.significand) & mask) != 0;
    u64 rounded = integer;
    if (fraction && ceil != v.sign) {
        ++rounded;
    }
    return round_pack(v.sign, rounded, 0, false);
}

// -1, 0 or +1, with an unordered pair (a NaN) as +1.
i32 compare_floats(u32 a, u32 b) {
    if (is_nan(a) || is_nan(b)) {
        return 1;
    }
    const bool a_zero = is_zero(a);
    const bool b_zero = is_zero(b);
    if (a_zero && b_zero) {
        return 0;
    }
    const bool a_negative = sign_of(a) && !a_zero;
    const bool b_negative = sign_of(b) && !b_zero;
    if (a_negative != b_negative) {
        return a_negative ? -1 : 1;
    }
    const u32 ma = a & 0x7FFFFFFFu;
    const u32 mb = b & 0x7FFFFFFFu;
    if (ma == mb) {
        return 0;
    }
    return (ma > mb) != a_negative ? 1 : -1;
}

void set_condition_codes(Machine& m, i32 order) {
    constexpr u16 kN = 0x08, kZ = 0x04, kNotNZVC = 0xFFF0;
    const u16 flags = order < 0 ? kN : order == 0 ? kZ : 0u;
    m.cpu.sr = static_cast<u16>((m.cpu.sr & kNotNZVC) | flags);
}

}

struct MathIeeeSingBasNatives {
    // IEEESPFix(d0)
    static void ieee_single_fix(void*, Machine& m) {
        native::set_result(m, fix_to_int(m.cpu.d[0]));
    }

    // IEEESPFlt(d0)
    static void ieee_single_flt(void*, Machine& m) {
        native::set_result(m, int_to_float(m.cpu.d[0]));
    }

    // IEEESPCmp(d0, d1)
    static void ieee_single_cmp(void*, Machine& m) {
        const i32 order = compare_floats(m.cpu.d[0], m.cpu.d[1]);
        set_condition_codes(m, order);
        native::set_result(m, static_cast<u32>(order));
    }

    // IEEESPTst(d0)
    static void ieee_single_tst(void*, Machine& m) {
        const i32 order = compare_floats(m.cpu.d[0], 0);
        set_condition_codes(m, order);
        native::set_result(m, static_cast<u32>(order));
    }

    // IEEESPAbs(d0)
    static void ieee_single_abs(void*, Machine& m) {
        native::set_result(m, m.cpu.d[0] & 0x7FFFFFFFu);
    }

    // IEEESPNeg(d0)
    static void ieee_single_neg(void*, Machine& m) {
        native::set_result(m, m.cpu.d[0] ^ kSignBit);
    }

    // IEEESPAdd(d0, d1)
    static void ieee_single_add(void*, Machine& m) {
        native::set_result(m, add_floats(m.cpu.d[0], m.cpu.d[1]));
    }

    // IEEESPSub(d0, d1)
    static void ieee_single_sub(void*, Machine& m) {
        native::set_result(m, add_floats(m.cpu.d[0], m.cpu.d[1] ^ kSignBit));
    }

    // IEEESPMul(d0, d1)
    static void ieee_single_mul(void*, Machine& m) {
        native::set_result(m, mul_floats(m.cpu.d[0], m.cpu.d[1]));
    }

    // IEEESPDiv(d0, d1)
    static void ieee_single_div(void*, Machine& m) {
        native::set_result(m, div_floats(m.cpu.d[0], m.cpu.d[1]));
    }

    // IEEESPFloor(d0)
    static void ieee_single_floor(void*, Machine& m) {
        native::set_result(m, floor_or_ceil(m.cpu.d[0], false));
    }

    // IEEESPCeil(d0)
    static void ieee_single_ceil(void*, Machine& m) {
        native::set_result(m, floor_or_ceil(m.cpu.d[0], true));
    }
};

namespace {

struct Function {
    u32 lvo;
    m68k::NativeFn fn;
    const char* name;
};

constexpr Function kFunctions[] = {
    {mathieeesingbas_lvo::IEEESPFix, MathIeeeSingBasNatives::ieee_single_fix, "IEEESPFix"},
    {mathieeesingbas_lvo::IEEESPFlt, MathIeeeSingBasNatives::ieee_single_flt, "IEEESPFlt"},
    {mathieeesingbas_lvo::IEEESPCmp, MathIeeeSingBasNatives::ieee_single_cmp, "IEEESPCmp"},
    {mathieeesingbas_lvo::IEEESPTst, MathIeeeSingBasNatives::ieee_single_tst, "IEEESPTst"},
    {mathieeesingbas_lvo::IEEESPAbs, MathIeeeSingBasNatives::ieee_single_abs, "IEEESPAbs"},
    {mathieeesingbas_lvo::IEEESPNeg, MathIeeeSingBasNatives::ieee_single_neg, "IEEESPNeg"},
    {mathieeesingbas_lvo::IEEESPAdd, MathIeeeSingBasNatives::ieee_single_add, "IEEESPAdd"},
    {mathieeesingbas_lvo::IEEESPSub, MathIeeeSingBasNatives::ieee_single_sub, "IEEESPSub"},
    {mathieeesingbas_lvo::IEEESPMul, MathIeeeSingBasNatives::ieee_single_mul, "IEEESPMul"},
    {mathieeesingbas_lvo::IEEESPDiv, MathIeeeSingBasNatives::ieee_single_div, "IEEESPDiv"},
    {mathieeesingbas_lvo::IEEESPFloor, MathIeeeSingBasNatives::ieee_single_floor, "IEEESPFloor"},
    {mathieeesingbas_lvo::IEEESPCeil, MathIeeeSingBasNatives::ieee_single_ceil, "IEEESPCeil"},
};

}

bool MathIeeeSingBasLibrary::init(Machine&, Exec& exec) {
    base_ = 0;
    for (NativeVector& v : vectors_) {
        v = NativeVector{nullptr, nullptr};
    }
    for (const Function& f : kFunctions) {
        vectors_[f.lvo / ndk::LIB_VECTSIZE - 1] = NativeVector{f.fn, f.name};
    }
    base_ = exec.make_native_library(kName, kHombreLibVersion, vectors_, kVectors, nullptr,
                                     kBaseBytes);
    return base_ != 0;
}

}
