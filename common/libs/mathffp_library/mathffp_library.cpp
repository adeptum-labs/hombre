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
#include "mathffp_library.hpp"

#include <utility>

namespace hombre {

using m68k::Machine;

namespace {

constexpr char kName[] = "mathffp.library";

// A number is 0.mantissa * 2^(exponent - 64): bits 31..8 hold the mantissa
// with its top bit set, bit 7 the sign and bits 6..0 the exponent in excess
// 64. A number whose low byte is 0 counts as zero.
constexpr u32 kSign = 0x80;
constexpr u32 kLargest = 0xFFFFFF7F;

struct Number {
    bool sign;
    u32 mantissa;
    i32 exponent;
};

bool is_zero(u32 x) { return (x & 0xFF) == 0; }

Number unpack(u32 x) { return {(x & kSign) != 0, x >> 8, static_cast<i32>(x & 0x7F) - 64}; }

u32 largest(bool sign) { return kLargest | (sign ? kSign : 0u); }

// mantissa has its top bit at 23, or at 24 after a carry.
u32 pack(bool sign, u32 mantissa, i32 exponent) {
    if ((mantissa >> 24) != 0) {
        mantissa >>= 1;
        ++exponent;
    }
    if (exponent > 63) {
        return largest(sign);
    }
    if (exponent < -64 || (exponent == -64 && !sign)) {
        return 0;
    }
    return (mantissa << 8) | (sign ? kSign : 0u) | static_cast<u32>(exponent + 64);
}

u32 add(u32 a, u32 b) {
    if (is_zero(a)) {
        return is_zero(b) ? 0 : b;
    }
    if (is_zero(b)) {
        return a;
    }
    Number big = unpack(a), small = unpack(b);
    if (big.exponent < small.exponent) {
        std::swap(big, small);
    }
    const u32 apart = static_cast<u32>(big.exponent - small.exponent);
    if (apart >= 24) {
        return pack(big.sign, big.mantissa, big.exponent);
    }
    const u64 m = u64(big.mantissa) << 24;
    const u64 n = (u64(small.mantissa) << 24) >> apart;
    bool sign = big.sign;
    u64 total;
    if (big.sign == small.sign) {
        total = m + n;
    } else if (m >= n) {
        total = m - n;
    } else {
        total = n - m;
        sign = !sign;
    }
    u32 t = static_cast<u32>((total + (1u << 23)) >> 24);
    if (t == 0) {
        return 0;
    }
    i32 e = big.exponent;
    while ((t >> 23) == 0) {
        t <<= 1;
        --e;
    }
    return pack(sign, t, e);
}

u32 negate(u32 x) { return is_zero(x) ? 0 : x ^ kSign; }

u32 multiply(u32 a, u32 b) {
    if (is_zero(a) || is_zero(b)) {
        return 0;
    }
    const Number x = unpack(a), y = unpack(b);
    const bool sign = x.sign != y.sign;
    i32 e = x.exponent + y.exponent;
    if (e > 63) {
        return largest(sign);
    }
    u64 p = u64(x.mantissa) * y.mantissa;
    if ((p >> 47) == 0) {
        p <<= 1;
        --e;
    }
    return pack(sign, static_cast<u32>((p + (1u << 23)) >> 24), e);
}

u32 divide(u32 a, u32 b) {
    if (is_zero(a)) {
        return 0;
    }
    const Number x = unpack(a);
    if (is_zero(b)) {
        return largest(x.sign);  // the largest number for a division by 0
    }
    const Number y = unpack(b);
    const bool sign = x.sign != y.sign;
    i32 e = x.exponent - y.exponent + 1;
    // Numbers that are not normalised must neither divide by 0 nor loop.
    if (x.mantissa == 0) {
        return 0;
    }
    if (y.mantissa == 0) {
        return largest(sign);
    }
    u64 q = (u64(x.mantissa) << 40) / y.mantissa;
    while ((q >> 40) == 0) {
        q <<= 1;
        --e;
    }
    while ((q >> 41) != 0) {
        q >>= 1;
        ++e;
    }
    if (e > 63) {
        return largest(sign);
    }
    return pack(sign, static_cast<u32>(((q >> 16) + 1) >> 1), e);
}

u32 from_integer(u32 x) {
    if (x == 0) {
        return 0;
    }
    const bool sign = (x >> 31) != 0;
    u64 m = sign ? 0u - x : x;
    i32 e = 32;
    while ((m >> 31) == 0) {
        m <<= 1;
        --e;
    }
    m += 0x80;
    if ((m >> 32) != 0) {
        m >>= 1;
        ++e;
    }
    return (static_cast<u32>(m >> 8) << 8) | (sign ? kSign : 0u) | static_cast<u32>(e + 64);
}

// Truncates towards 0, and saturates.
u32 to_integer(u32 x) {
    if (is_zero(x)) {
        return 0;
    }
    const Number n = unpack(x);
    if (n.exponent > 32 || (n.exponent == 32 && !n.sign)) {
        return n.sign ? 0x80000000u : 0x7FFFFFFFu;
    }
    if (n.exponent <= 0) {
        return 0;
    }
    const u32 r = n.exponent <= 24 ? n.mantissa >> (24 - n.exponent)
                                   : n.mantissa << (n.exponent - 24);
    if (n.sign && r > 0x80000000u) {
        return 0x80000000u;
    }
    return n.sign ? 0u - r : r;
}

// SPFloor, or SPCeil with up.
u32 whole(u32 x, bool up) {
    if (is_zero(x)) {
        return 0;
    }
    const Number n = unpack(x);
    if (n.exponent >= 24) {
        return x;
    }
    u32 units = 0;
    bool fraction = true;
    if (n.exponent > 0) {
        const u32 shift = static_cast<u32>(24 - n.exponent);
        units = n.mantissa >> shift;
        fraction = (n.mantissa & ((1u << shift) - 1)) != 0;
    }
    if (fraction && up != n.sign) {
        ++units;
    }
    if (units == 0) {
        return 0;
    }
    i32 e = 24;
    while ((units >> 23) == 0) {
        units <<= 1;
        --e;
    }
    return pack(n.sign, units, e);
}

i64 order_key(u32 x) {
    if (is_zero(x)) {
        return 0;
    }
    const i64 size = (i64(x & 0x7F) << 24) | (x >> 8);
    return (x & kSign) != 0 ? -size : size;
}

void set_condition_codes(Machine& m, i32 order) {
    constexpr u16 kN = 0x08, kZ = 0x04, kNotNZVC = 0xFFF0;
    const u16 flags = order < 0 ? kN : order == 0 ? kZ : 0u;
    m.cpu.sr = static_cast<u16>((m.cpu.sr & kNotNZVC) | flags);
}

}

struct MathFfpNatives {
    // SPFix(d0)
    static void sp_fix(void*, Machine& m) {
        native::set_result(m, to_integer(m.cpu.d[0]));
    }

    // SPFlt(d0)
    static void sp_flt(void*, Machine& m) {
        native::set_result(m, from_integer(m.cpu.d[0]));
    }

    // SPCmp(d0, d1): the first number is in D1 and the second in D0. The
    // result tells how D1 stands to D0, the condition codes how D0 stands to
    // D1, which is the other way round.
    static void sp_cmp(void*, Machine& m) {
        const i32 result = order_key(m.cpu.d[1]) < order_key(m.cpu.d[0])
                               ? -1
                               : order_key(m.cpu.d[1]) > order_key(m.cpu.d[0]) ? 1 : 0;
        m.cpu.d[0] = static_cast<u32>(result);
        set_condition_codes(m, -result);
    }

    // SPTst(d1)
    static void sp_tst(void*, Machine& m) {
        const i32 result = order_key(m.cpu.d[1]) < 0 ? -1 : order_key(m.cpu.d[1]) > 0 ? 1 : 0;
        m.cpu.d[0] = static_cast<u32>(result);
        set_condition_codes(m, result);
    }

    // SPAbs(d0)
    static void sp_abs(void*, Machine& m) {
        const u32 x = m.cpu.d[0];
        native::set_result(m, is_zero(x) ? 0 : x & ~kSign);
    }

    // SPNeg(d0)
    static void sp_neg(void*, Machine& m) {
        native::set_result(m, negate(m.cpu.d[0]));
    }

    // SPAdd(d0, d1)
    static void sp_add(void*, Machine& m) {
        native::set_result(m, add(m.cpu.d[0], m.cpu.d[1]));
    }

    // SPSub(d0, d1)
    static void sp_sub(void*, Machine& m) {
        native::set_result(m, add(m.cpu.d[0], negate(m.cpu.d[1])));
    }

    // SPMul(d0, d1)
    static void sp_mul(void*, Machine& m) {
        native::set_result(m, multiply(m.cpu.d[0], m.cpu.d[1]));
    }

    // SPDiv(d0, d1)
    static void sp_div(void*, Machine& m) {
        native::set_result(m, divide(m.cpu.d[0], m.cpu.d[1]));
    }

    // SPFloor(d0)
    static void sp_floor(void*, Machine& m) {
        native::set_result(m, whole(m.cpu.d[0], false));
    }

    // SPCeil(d0)
    static void sp_ceil(void*, Machine& m) {
        native::set_result(m, whole(m.cpu.d[0], true));
    }
};

namespace {

struct Function {
    u32 lvo;
    m68k::NativeFn fn;
    const char* name;
};

constexpr Function kFunctions[] = {
    {mathffp_lvo::SPFix, MathFfpNatives::sp_fix, "SPFix"},
    {mathffp_lvo::SPFlt, MathFfpNatives::sp_flt, "SPFlt"},
    {mathffp_lvo::SPCmp, MathFfpNatives::sp_cmp, "SPCmp"},
    {mathffp_lvo::SPTst, MathFfpNatives::sp_tst, "SPTst"},
    {mathffp_lvo::SPAbs, MathFfpNatives::sp_abs, "SPAbs"},
    {mathffp_lvo::SPNeg, MathFfpNatives::sp_neg, "SPNeg"},
    {mathffp_lvo::SPAdd, MathFfpNatives::sp_add, "SPAdd"},
    {mathffp_lvo::SPSub, MathFfpNatives::sp_sub, "SPSub"},
    {mathffp_lvo::SPMul, MathFfpNatives::sp_mul, "SPMul"},
    {mathffp_lvo::SPDiv, MathFfpNatives::sp_div, "SPDiv"},
    {mathffp_lvo::SPFloor, MathFfpNatives::sp_floor, "SPFloor"},
    {mathffp_lvo::SPCeil, MathFfpNatives::sp_ceil, "SPCeil"},
};

}

bool MathFfpLibrary::init(Machine&, Exec& exec) {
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
