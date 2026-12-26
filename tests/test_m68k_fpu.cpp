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

// The arithmetic of the 68040's floating-point unit: against the host's for
// what IEEE says, against numbers worked out by hand for what is a 68k's own.

#include "check.hpp"
#include "m68k/fpu.hpp"
#include "m68k/fpu_float.hpp"

#include <cfenv>
#include <cmath>
#include <cstring>
#include <initializer_list>

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::m68k::fpu;

namespace {

constexpr u32 kPc = 0x1234;
constexpr u32 kN = 1u << 27;
constexpr u32 kZ = 1u << 26;
constexpr u32 kI = 1u << 25;
constexpr u32 kNanBit = 1u << 24;

// FPCR's fields.
constexpr u32 kToSingle = 0x40;
constexpr u32 kToDouble = 0x80;
constexpr u32 kModes[4] = {0x00, 0x10, 0x20, 0x30};
constexpr int kHostModes[4] = {FE_TONEAREST, FE_TOWARDZERO, FE_DOWNWARD, FE_UPWARD};

u64 next_random(u64& state) {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
}

template <typename To, typename From>
To bits_as(From from) {
    static_assert(sizeof(To) == sizeof(From));
    To to;
    std::memcpy(&to, &from, sizeof to);
    return to;
}

FpuRegister reg(u32 a, u32 b, u32 c) {
    return FpuRegister{{a, b, c}};
}
FpuRegister of_double(double v) {
    return to_register(from_double(bits_as<u64>(v)));
}
FpuRegister of_long_double(long double v) {
    u8 raw[16] = {};
    std::memcpy(raw, &v, 10);
    u64 mantissa = 0;
    u16 top = 0;
    std::memcpy(&mantissa, raw, 8);
    std::memcpy(&top, raw + 8, 2);
    return reg(static_cast<u32>(top) << 16, static_cast<u32>(mantissa >> 32),
               static_cast<u32>(mantissa));
}

void check_register(const FpuRegister& got, const FpuRegister& want, const char* what) {
    ++check::checks_run;
    if (got.word[0] != want.word[0] || got.word[1] != want.word[1] ||
        got.word[2] != want.word[2]) {
        std::fprintf(stderr, "%s: %08x %08x %08x, not %08x %08x %08x\n", what, got.word[0],
                     got.word[1], got.word[2], want.word[0], want.word[1], want.word[2]);
        std::abort();
    }
}

// Command words: FPm to FPn, and an operand to FPn.
constexpr u32 between(u32 operation, u32 from, u32 to) {
    return from << 10 | to << 7 | operation;
}
constexpr u32 operand_to(FloatFormat format, u32 operation, u32 to) {
    return 0x4000 | static_cast<u32>(format) << 10 | to << 7 | operation;
}
constexpr u32 stored(FloatFormat format, u32 from, u32 k = 0) {
    return 0x6000 | static_cast<u32>(format) << 10 | from << 7 | k;
}

struct Unit {
    FpuState f{};

    explicit Unit(u32 fpcr = 0) {
        start(f);
        f.fpcr = fpcr;
    }

    // FP1 op FP0, with FP1 the destination.
    FpuRegister run(u32 operation, const FpuRegister& destination, const FpuRegister& source) {
        f.r[0] = source;
        f.r[1] = destination;
        operate(f, between(operation, 0, 1), nullptr, kPc);
        return f.r[1];
    }
    u32 exceptions() const { return f.fpsr & 0xFF00; }
    u32 conditions() const { return f.fpsr & (kN | kZ | kI | kNanBit); }
};

const FpuRegister kInf = reg(0x7FFF0000, 0, 0);
const FpuRegister kMinusInf = reg(0xFFFF0000, 0, 0);
const FpuRegister kMadeNan = reg(0x7FFF0000, 0xFFFFFFFF, 0xFFFFFFFF);
const FpuRegister kOne = reg(0x3FFF0000, 0x80000000, 0);
const FpuRegister kMinusOne = reg(0xBFFF0000, 0x80000000, 0);
const FpuRegister kZeroReg = reg(0, 0, 0);
const FpuRegister kMinusZero = reg(0x80000000, 0, 0);

constexpr u32 kFmove = 0x00, kFint = 0x01, kFintrz = 0x03, kFsqrt = 0x04, kFabs = 0x18,
              kFneg = 0x1A, kFgetexp = 0x1E, kFgetman = 0x1F, kFdiv = 0x20, kFmod = 0x21,
              kFadd = 0x22, kFmul = 0x23, kFsgldiv = 0x24, kFrem = 0x25, kFscale = 0x26,
              kFsglmul = 0x27, kFsub = 0x28, kFcmp = 0x38, kFtst = 0x3A;

// A double of any kind: mostly near enough to another for the operations to
// have something to do, some of any exponent, some at the edges.
double random_double(u64& state) {
    const u64 r = next_random(state);
    const u64 kind = next_random(state) % 16;
    if (kind == 0) {
        const double edges[] = {0.0, -0.0, 1.0, -1.0, INFINITY, -INFINITY, 0x1p-1074, 0x1p-1022,
                                0x1.fffffffffffffp1023, -0x1.fffffffffffffp1023, 0.5, 3.0};
        return edges[r % (sizeof edges / sizeof edges[0])];
    }
    if (kind < 5) {
        const double v = bits_as<double>(r);
        return std::isnan(v) ? 1.5 : v;
    }
    // Few bits in the mantissa now and then, so that ties and exact results
    // come up.
    const u64 fraction = kind < 9 ? (r & 0xFFFFFFFFFFFFF) & (~u64{0} << (next_random(state) % 52))
                                  : r & 0xFFFFFFFFFFFFF;
    return bits_as<double>((r & (u64{1} << 63)) | (1023 - 30 + next_random(state) % 60) << 52 |
                           fraction);
}

// The exceptions both units see alike: a 68040 calls an overflow inexact only
// when bits were lost besides, and an exact denormal an underflow.
u32 shared(u32 exceptions) {
    return exceptions & ~(kUnfl | ((exceptions & kOvfl) != 0 ? kInex2 : 0));
}

u32 host_exceptions() {
    return (std::fetestexcept(FE_INVALID) != 0 ? kOperr : 0) |
           (std::fetestexcept(FE_OVERFLOW) != 0 ? kOvfl : 0) |
           (std::fetestexcept(FE_DIVBYZERO) != 0 ? kDz : 0) |
           (std::fetestexcept(FE_INEXACT) != 0 ? kInex2 : 0);
}

// Every rounding of +, -, *, / and the square root to double and single, by
// FPCR and by the instruction, is the host's.
void rounds_as_ieee_says() {
    u64 state = 0x6804068040;
    for (u32 i = 0; i < 60000; ++i) {
        const u32 mode = i % 4;
        volatile double a = random_double(state);
        volatile double b = random_double(state);
        const u32 which = i / 4 % 5;
        volatile double want = 0;
        std::fesetround(kHostModes[mode]);
        std::feclearexcept(FE_ALL_EXCEPT);
        switch (which) {
        case 0: want = a + b; break;
        case 1: want = a - b; break;
        case 2: want = a * b; break;
        case 3: want = a / b; break;
        default: want = std::sqrt(b); break;
        }
        const u32 flags = host_exceptions();
        std::fesetround(FE_TONEAREST);
        const u32 operations[] = {kFadd, kFsub, kFmul, kFdiv, kFsqrt};
        const u32 forced[] = {0x66, 0x6C, 0x67, 0x64, 0x45};
        const FpuRegister expected = std::isnan(want) ? kMadeNan : of_double(want);
        Unit by_mode(kToDouble | kModes[mode]);
        check_register(by_mode.run(operations[which], of_double(a), of_double(b)), expected,
                       "double by FPCR");
        CHECK_EQ(shared(by_mode.exceptions()), shared(flags));
        Unit by_name(kToSingle | kModes[mode]);
        check_register(by_name.run(forced[which], of_double(a), of_double(b)), expected,
                       "double by instruction");

        volatile float c = static_cast<float>(a);
        volatile float d = static_cast<float>(b);
        volatile float small = 0;
        std::fesetround(kHostModes[mode]);
        std::feclearexcept(FE_ALL_EXCEPT);
        switch (which) {
        case 0: small = c + d; break;
        case 1: small = c - d; break;
        case 2: small = c * d; break;
        case 3: small = c / d; break;
        default: small = std::sqrt(d); break;
        }
        const u32 small_flags = host_exceptions();
        std::fesetround(FE_TONEAREST);
        const u32 forced_single[] = {0x62, 0x68, 0x63, 0x60, 0x41};
        Unit single(kToDouble | kModes[mode]);
        check_register(single.run(forced_single[which], of_double(c), of_double(d)),
                       std::isnan(small) ? kMadeNan : of_double(small), "single");
        CHECK_EQ(shared(single.exceptions()), shared(small_flags));
    }
}

// Extended precision against the host's extended numbers, in the range where
// the two are the same.
void rounds_extended_numbers() {
    u64 state = 0x68882;
    for (u32 i = 0; i < 40000; ++i) {
        const auto any = [&] {
            const long double v = static_cast<long double>(next_random(state) | 1ull << 63);
            const long double scaled = std::ldexp(v, static_cast<int>(next_random(state) % 90) - 90);
            return (next_random(state) & 1) != 0 ? -scaled : scaled;
        };
        volatile long double a = any();
        volatile long double b = any();
        volatile long double want = 0;
        const u32 mode = i % 4;
        std::fesetround(kHostModes[mode]);
        u32 operation = kFadd;
        switch (i / 4 % 8) {
        case 0: want = a + b; break;
        case 1: want = a - b; operation = kFsub; break;
        case 2: want = a * b; operation = kFmul; break;
        case 3: want = a / b; operation = kFdiv; break;
        case 4: b = b < 0 ? -b : b; want = std::sqrt(b); operation = kFsqrt; break;
        case 5: want = std::fmod(a, b); operation = kFmod; break;
        case 6: want = std::remainder(a, b); operation = kFrem; break;
        default: want = std::rint(b); operation = kFint; break;
        }
        std::fesetround(FE_TONEAREST);
        Unit u(kModes[mode]);
        check_register(u.run(operation, of_long_double(a), of_long_double(b)),
                       of_long_double(want), "extended");
    }
}

void compares_as_ieee_says() {
    u64 state = 0x68881;
    for (u32 i = 0; i < 20000; ++i) {
        const double a = random_double(state);
        const double b = i % 7 == 0 ? a : random_double(state);
        Unit u;
        u.run(kFcmp, of_double(a), of_double(b));
        CHECK_EQ((u.conditions() & kZ) != 0, a == b);
        // N is the sign of a difference that is not zero.
        if (a != b) {
            CHECK_EQ((u.conditions() & kN) != 0, a < b);
        } else {
            CHECK_EQ((u.conditions() & kN) != 0, std::signbit(a));
        }
        CHECK_EQ(u.conditions() & (kI | kNanBit), 0u);
        CHECK(condition(u.f, 0x12, kPc) == (a > b ? Condition::True : Condition::False));
        CHECK(condition(u.f, 0x13, kPc) == (a >= b ? Condition::True : Condition::False));
        CHECK(condition(u.f, 0x14, kPc) == (a < b ? Condition::True : Condition::False));
        CHECK(condition(u.f, 0x15, kPc) == (a <= b ? Condition::True : Condition::False));
        CHECK(condition(u.f, 0x0E, kPc) == (a != b ? Condition::True : Condition::False));
    }
}

void every_predicate() {
    // What the 16 predicates that take no exception come to, a bit each, for
    // greater, equal, less and unordered.
    const u32 conditions[] = {0, kZ, kN, kNanBit};
    const auto expected = [](u32 predicate, u32 relation) {
        const bool gt = relation == 0;
        const bool eq = relation == 1;
        const bool lt = relation == 2;
        const bool un = relation == 3;
        switch (predicate) {
        case 0x0: return false;
        case 0x1: return eq;
        case 0x2: return gt;
        case 0x3: return gt || eq;
        case 0x4: return lt;
        case 0x5: return lt || eq;
        case 0x6: return gt || lt;
        case 0x7: return !un;
        case 0x8: return un;
        case 0x9: return un || eq;
        case 0xA: return un || gt;
        case 0xB: return un || gt || eq;
        case 0xC: return un || lt;
        case 0xD: return un || lt || eq;
        case 0xE: return !eq;
        default: return true;
        }
    };
    for (u32 relation = 0; relation < 4; ++relation) {
        for (u32 predicate = 0; predicate < 32; ++predicate) {
            Unit u;
            u.f.fpsr = conditions[relation];
            const Condition got = condition(u.f, predicate, kPc);
            CHECK(got == (expected(predicate & 15, relation) ? Condition::True
                                                             : Condition::False));
            const bool bsun = relation == 3 && predicate >= 16;
            CHECK_EQ(u.f.fpsr & 0xFFFF, bsun ? kBsun | 0x80 : 0u);
            u.f.fpcr = kBsun;
            u.f.fpiar = 0;
            CHECK_EQ(condition(u.f, predicate, kPc) == Condition::Unordered, bsun);
            CHECK_EQ(u.f.fpiar, bsun ? kPc : 0u);
        }
    }
}

void a_68k_has_its_own_small_numbers() {
    // Exponent 0 is worth 2^-16383, with the integer bit set or clear.
    const FpuRegister least_normal = reg(0, 0x80000000, 0);
    const FpuRegister half_of_it = reg(0, 0x40000000, 0);
    const FpuRegister two = reg(0x40000000, 0x80000000, 0);
    Unit u;
    check_register(u.run(kFmove, kOne, least_normal), least_normal, "2^-16383");
    CHECK_EQ(u.exceptions(), 0u);
    check_register(u.run(kFdiv, least_normal, two), half_of_it, "2^-16384");
    CHECK_EQ(u.exceptions(), kUnfl);  // exact, but below the normal numbers
    CHECK_EQ(u.f.fpsr & 0xF8, 0u);    // and so not one of the accrued ones
    check_register(u.run(kFadd, half_of_it, half_of_it), least_normal, "2^-16383 of halves");
    CHECK_EQ(u.exceptions(), 0u);
    check_register(u.run(kFmul, reg(0x00010000, 0x80000000, 0), two),
                   reg(0x00020000, 0x80000000, 0), "2^-16381");
    // The smallest number, halved, rounds to even: 0, inexact.
    const FpuRegister least = reg(0, 0, 1);
    check_register(u.run(kFdiv, least, two), kZeroReg, "too small");
    CHECK_EQ(u.exceptions(), kUnfl | kInex2);
    CHECK_EQ(u.f.fpsr & 0xF8, 0x28u);
    CHECK_EQ(u.conditions(), kZ);
    Unit up(0x30);
    check_register(up.run(kFdiv, least, two), least, "too small, up");
    // Unnormals are numbers, and come out normal.
    check_register(u.run(kFmove, kOne, reg(0x40010000, 0x10000000, 0)),
                   reg(0x3FFE0000, 0x80000000, 0), "unnormal");
    check_register(u.run(kFmove, kOne, reg(0x40010000, 0, 0)), kZeroReg, "unnormal zero");
}

void special_operands() {
    struct Case {
        u32 operation;
        FpuRegister destination;
        FpuRegister source;
        FpuRegister result;
        u32 exceptions;
    };
    const Case cases[] = {
        {kFadd, kInf, kMinusInf, kMadeNan, kOperr},
        {kFadd, kInf, kInf, kInf, 0},
        {kFsub, kInf, kInf, kMadeNan, kOperr},
        {kFsub, kOne, kInf, kMinusInf, 0},
        {kFadd, kZeroReg, kMinusZero, kZeroReg, 0},
        {kFadd, kMinusZero, kMinusZero, kMinusZero, 0},
        {kFsub, kOne, kOne, kZeroReg, 0},
        {kFmul, kZeroReg, kInf, kMadeNan, kOperr},
        {kFmul, kMinusOne, kInf, kMinusInf, 0},
        {kFmul, kMinusOne, kZeroReg, kMinusZero, 0},
        {kFdiv, kOne, kZeroReg, kInf, kDz},
        {kFdiv, kOne, kMinusZero, kMinusInf, kDz},
        {kFdiv, kInf, kZeroReg, kInf, 0},
        {kFdiv, kZeroReg, kZeroReg, kMadeNan, kOperr},
        {kFdiv, kInf, kInf, kMadeNan, kOperr},
        {kFdiv, kMinusOne, kInf, kMinusZero, 0},
        {kFsqrt, kOne, kMinusOne, kMadeNan, kOperr},
        {kFsqrt, kOne, kMinusZero, kMinusZero, 0},
        {kFsqrt, kOne, kInf, kInf, 0},
        {kFsqrt, kOne, kMinusInf, kMadeNan, kOperr},
        {kFabs, kOne, kMinusInf, kInf, 0},
        {kFneg, kOne, kZeroReg, kMinusZero, 0},
        {kFint, kOne, kMinusInf, kMinusInf, 0},
        {kFint, kOne, reg(0xBFFD0000, 0x80000000, 0), kMinusZero, kInex2},
        {kFgetexp, kOne, reg(0xC0050000, 0x90000000, 0), reg(0x40010000, 0xC0000000, 0), 0},
        {kFgetexp, kOne, kMinusZero, kMinusZero, 0},
        {kFgetexp, kOne, kInf, kMadeNan, kOperr},
        {kFgetman, kOne, reg(0xC0050000, 0x90000000, 0), reg(0xBFFF0000, 0x90000000, 0), 0},
        {kFmod, kInf, kOne, kMadeNan, kOperr},
        {kFmod, kOne, kZeroReg, kMadeNan, kOperr},
        {kFmod, kMinusOne, kInf, kMinusOne, 0},
        {kFrem, kMinusZero, kOne, kMinusZero, 0},
        {kFscale, kOne, kInf, kMadeNan, kOperr},
        {kFscale, kMinusInf, kOne, kMinusInf, 0},
        {kFscale, kOne, reg(0x40010000, 0xB0000000, 0), reg(0x40040000, 0x80000000, 0), 0},
    };
    u32 index = 0;
    for (const Case& c : cases) {
        char name[32];
        std::snprintf(name, sizeof name, "special operand %u", index++);
        Unit u;
        check_register(u.run(c.operation, c.destination, c.source), c.result, name);
        CHECK_EQ(u.exceptions(), c.exceptions);
        CHECK_EQ(u.f.pending, 0u);
    }
    // x - x is -0 only when rounding down.
    Unit down(0x20);
    check_register(down.run(kFsub, kOne, kOne), kMinusZero, "x - x down");
    CHECK_EQ(down.conditions(), kN | kZ);
}

void nans() {
    const FpuRegister quiet = reg(0x7FFF0000, 0xC0000000, 0x123);
    const FpuRegister other = reg(0xFFFF0000, 0x40000000, 0x456);
    const FpuRegister loud = reg(0x7FFF0000, 0x80000000, 0x789);
    const FpuRegister hushed = reg(0x7FFF0000, 0xC0000000, 0x789);
    Unit u;
    check_register(u.run(kFadd, kOne, quiet), quiet, "NaN source");
    CHECK_EQ(u.exceptions(), 0u);
    CHECK_EQ(u.conditions(), kNanBit);
    check_register(u.run(kFmul, other, kOne), other, "NaN destination");
    CHECK_EQ(u.conditions(), kNanBit | kN);
    check_register(u.run(kFmul, other, quiet), other, "two NaNs");
    check_register(u.run(kFadd, kOne, loud), hushed, "signalling NaN");
    CHECK_EQ(u.exceptions(), kSnan);
    CHECK_EQ(u.f.fpsr & 0xF8, 0x80u);
    check_register(u.run(kFmove, loud, quiet), quiet, "FMOVE over a NaN");
    CHECK_EQ(u.exceptions(), 0u);
    u.run(kFcmp, kOne, quiet);
    CHECK_EQ(u.conditions(), kNanBit);
    u.run(kFtst, kOne, loud);
    CHECK_EQ(u.exceptions(), kSnan);
    CHECK_EQ(u.conditions(), kNanBit);
}

void overflow_goes_where_the_mode_says() {
    const FpuRegister most = reg(0x7FFE0000, 0xFFFFFFFF, 0xFFFFFFFF);
    const FpuRegister minus_most = reg(0xFFFE0000, 0xFFFFFFFF, 0xFFFFFFFF);
    const FpuRegister plus[4] = {kInf, most, most, kInf};
    const FpuRegister minus[4] = {kMinusInf, minus_most, kMinusInf, minus_most};
    for (u32 mode = 0; mode < 4; ++mode) {
        Unit u(kModes[mode]);
        check_register(u.run(kFadd, most, most), plus[mode], "overflow");
        CHECK_EQ(u.exceptions() & kOvfl, kOvfl);
        CHECK_EQ(u.f.fpsr & 0x48, 0x48u);
        check_register(u.run(kFadd, minus_most, minus_most), minus[mode], "negative overflow");
        // To single, whose largest number has fewer bits.
        Unit s(kToSingle | kModes[mode]);
        check_register(s.run(kFmove, kOne, reg(0x407F0000, 0x80000000, 0)),
                       mode == 0 || mode == 3 ? kInf : reg(0x407E0000, 0xFFFFFF00, 0),
                       "single overflow");
    }
}

void single_multiply_and_divide() {
    // The operands are cut to 24 bits, and the exponent keeps its range.
    const FpuRegister a = reg(0x50000000, 0x80000180, 0);
    Unit u(kToDouble);
    check_register(u.run(kFsglmul, a, a), reg(0x60010000, 0x80000200, 0), "FSGLMUL");
    check_register(u.run(kFsgldiv, kOne, reg(0x50000000, 0xC0000000, 0)),
                   reg(0x2FFD0000, 0xAAAAAB00, 0), "FSGLDIV");
    CHECK_EQ(u.exceptions(), kInex2);
}

void quotient_byte() {
    Unit u;
    const FpuRegister seven = to_register(from_integer(7));
    const FpuRegister thousand = to_register(from_integer(-1000));
    check_register(u.run(kFmod, thousand, seven), to_register(from_integer(-6)), "FMOD");
    CHECK_EQ((u.f.fpsr >> 16) & 0xFF, 0x80u | (142 & 0x7F));
    check_register(u.run(kFrem, thousand, seven), kOne, "FREM");
    CHECK_EQ((u.f.fpsr >> 16) & 0xFF, 0x80u | (143 & 0x7F));
    u.run(kFadd, kOne, kOne);  // which leaves it
    CHECK_EQ((u.f.fpsr >> 16) & 0xFF, 0x80u | (143 & 0x7F));
}

void formats_in() {
    Unit u;
    const u32 minus_two[3] = {0xFFFFFFFE, 0, 0};
    const FpuRegister want = reg(0xC0000000, 0x80000000, 0);
    for (FloatFormat format : {FloatFormat::Long, FloatFormat::Word, FloatFormat::Byte}) {
        operate(u.f, operand_to(format, kFmove, 3), minus_two, kPc);
        check_register(u.f.r[3], want, "integer in");
    }
    CHECK_EQ(u.f.fpiar, kPc);
    const u32 least[3] = {0x80000000, 0, 0};
    operate(u.f, operand_to(FloatFormat::Long, kFmove, 3), least, kPc);
    check_register(u.f.r[3], reg(0xC01E0000, 0x80000000, 0), "-2^31");
    const u32 single[3] = {0x00000001, 0, 0};  // a denormal
    operate(u.f, operand_to(FloatFormat::Single, kFmove, 3), single, kPc);
    check_register(u.f.r[3], reg(0x3F6A0000, 0x80000000, 0), "2^-149");
    CHECK_EQ(u.exceptions(), 0u);
    const u32 loud[3] = {0x7FF00000, 0x00000001, 0};
    operate(u.f, operand_to(FloatFormat::Double, kFadd, 3), loud, kPc);
    check_register(u.f.r[3], reg(0x7FFF0000, 0xC0000000, 0x00000800), "signalling double");
    CHECK_EQ(u.exceptions(), kSnan);
}

void formats_out() {
    u64 state = 0x040;
    for (u32 i = 0; i < 20000; ++i) {
        const u32 mode = i % 4;
        volatile double v = random_double(state);
        Unit u(kToSingle | kModes[mode]);
        u.f.r[2] = of_double(v);
        u32 out[3] = {};
        store(u.f, stored(FloatFormat::Double, 2), 0, out, kPc);
        CHECK_EQ(static_cast<u64>(out[0]) << 32 | out[1], bits_as<u64>(static_cast<double>(v)));
        CHECK_EQ(u.exceptions() & ~kUnfl, 0u);
        std::fesetround(kHostModes[mode]);
        volatile float small = static_cast<float>(v);
        volatile double whole = std::rint(v);
        std::fesetround(FE_TONEAREST);
        store(u.f, stored(FloatFormat::Single, 2), 0, out, kPc);
        CHECK_EQ(out[0], bits_as<u32>(static_cast<float>(small)));
        const struct {
            FloatFormat format;
            double least;
            double most;
            u32 mask;
        } integers[] = {{FloatFormat::Long, -2147483648.0, 2147483647.0, 0xFFFFFFFF},
                        {FloatFormat::Word, -32768.0, 32767.0, 0xFFFF},
                        {FloatFormat::Byte, -128.0, 127.0, 0xFF}};
        for (const auto& to : integers) {
            store(u.f, stored(to.format, 2), 0, out, kPc);
            const double kept = whole < to.least ? to.least : (whole > to.most ? to.most : whole);
            CHECK_EQ(out[0] & to.mask,
                     static_cast<u32>(static_cast<i64>(kept)) & to.mask);
            CHECK_EQ(u.exceptions(),
                     kept != whole ? kOperr : (whole != v ? static_cast<u32>(kInex2) : 0u));
        }
    }
    Unit u;
    u.f.r[0] = reg(0x7FFF0000, 0x92345678, 0x9ABCDEF0);
    u32 out[3] = {};
    store(u.f, stored(FloatFormat::Word, 0), 0, out, kPc);
    CHECK_EQ(out[0] & 0xFFFF, 0xD234u);
    CHECK_EQ(u.exceptions(), kSnan);
    store(u.f, stored(FloatFormat::Extended, 0), 0, out, kPc);
    CHECK_EQ(out[0], 0x7FFF0000u);
    CHECK_EQ(out[1], 0xD2345678u);
    CHECK_EQ(out[2], 0x9ABCDEF0u);
    // The conditions stay those of the last operation.
    CHECK_EQ(u.conditions(), 0u);
}

void enabled_exceptions_wait_for_the_next_instruction() {
    // An invalid operation leaves the register alone, an overflow does not.
    Unit u(kOperr | kOvfl | kInex2);
    check_register(u.run(kFsqrt, kOne, kMinusOne), kOne, "kept destination");
    CHECK_EQ(u.f.pending, 52u);
    CHECK_EQ(u.f.fpiar, kPc);
    u32 frame[25] = {};
    CHECK_EQ(save(u.f, frame), 13u);
    CHECK_EQ(u.f.pending, 0u);
    CHECK_EQ(frame[0], 0x41300000u);
    CHECK_EQ(frame[4], 0x00850000u);  // the command, FSQRT as the unit has it
    CHECK_EQ(frame[6], 0x04000000u);  // E1
    CHECK_EQ(frame[7], 0x3FFF0000u);  // the destination
    CHECK_EQ(frame[10], 0xBFFF0000u);  // the source
    CHECK_EQ(frame[11], 0x80000000u);
    CHECK_EQ(save(u.f, frame + 20), 1u);
    CHECK_EQ(frame[20], 0x41000000u);

    // Put back it is pending again, unless the program cleared E1.
    restore(u.f, frame);
    CHECK_EQ(u.f.pending, 52u);
    CHECK_EQ(u.f.source.word[0], 0xBFFF0000u);
    frame[6] = 0;
    restore(u.f, frame);
    CHECK_EQ(u.f.pending, 0u);

    const FpuRegister most = reg(0x7FFE0000, 0xFFFFFFFF, 0xFFFFFFFF);
    check_register(u.run(kFadd, most, most), kInf, "overflow taken");
    CHECK_EQ(u.f.pending, 53u);
    u.f.pending = 0;
    u.run(kFdiv, kOne, to_register(from_integer(3)));
    CHECK_EQ(u.f.pending, 49u);
    u.f.pending = 0;
    u.f.fpcr = kInex2;  // an overflow is inexact as well
    u.run(kFadd, reg(0x7FFE0000, 0x80000000, 0), reg(0x7FFE0000, 0x80000000, 0));
    CHECK_EQ(u.exceptions(), kOvfl);
    CHECK_EQ(u.f.pending, 49u);
    u.f.pending = 0;
    u.f.fpcr = kDz | kSnan;
    check_register(u.run(kFdiv, kOne, kZeroReg), kOne, "kept over a division by zero");
    CHECK_EQ(u.f.pending, 50u);
    u.f.pending = 0;
    const FpuRegister loud = reg(0x7FFF0000, 0x80000000, 1);
    check_register(u.run(kFmove, kOne, loud), kOne, "kept over a signalling NaN");
    CHECK_EQ(u.f.pending, 54u);
}

void state_frames() {
    FpuState f{};
    u32 frame[25] = {};
    CHECK_EQ(save(f, frame), 1u);
    CHECK_EQ(frame[0], 0u);
    start(f);
    check_register(f.r[7], kMadeNan, "a register after reset");
    f.r[2] = kOne;
    f.fpcr = 0x10;
    CHECK_EQ(save(f, frame), 1u);
    CHECK_EQ(frame[0], 0x41000000u);
    restore(f, frame);
    check_register(f.r[2], kOne, "a register over an idle frame");
    CHECK_EQ(f.fpcr, 0x10u);
    frame[0] = 0;
    restore(f, frame);
    CHECK_EQ(f.used, 0u);
    CHECK_EQ(f.fpcr, 0u);
    CHECK_EQ(frame_longs(0x00FF1234), 1u);
    CHECK_EQ(frame_longs(0x41000000), 1u);
    CHECK_EQ(frame_longs(0x41300000), 13u);
    CHECK_EQ(frame_longs(0x41600000), 25u);
    CHECK_EQ(frame_longs(0x1F180000), 0u);  // a 68881's
    CHECK_EQ(frame_longs(0x40000000), 0u);
}

}

int main() {
    rounds_as_ieee_says();
    rounds_extended_numbers();
    compares_as_ieee_says();
    every_predicate();
    a_68k_has_its_own_small_numbers();
    special_operands();
    nans();
    overflow_goes_where_the_mode_says();
    single_multiply_and_divide();
    quotient_byte();
    formats_in();
    formats_out();
    enabled_exceptions_wait_for_the_next_instruction();
    state_frames();
    return check::finish("test_m68k_fpu");
}
