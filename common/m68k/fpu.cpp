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

#include "fpu.hpp"

#include "fpu_decimal.hpp"
#include "fpu_float.hpp"
#include "fpu_functions.hpp"

namespace hombre::m68k::fpu {

namespace {

// The condition codes in FPSR.
constexpr u32 kNegative = 1u << 27;
constexpr u32 kZero = 1u << 26;
constexpr u32 kInfinite = 1u << 25;
constexpr u32 kUnordered = 1u << 24;
constexpr u32 kConditions = kNegative | kZero | kInfinite | kUnordered;
constexpr u32 kQuotient = 0x00FF0000;
constexpr u32 kExceptions = 0xFF00;

// The accrued exceptions.
constexpr u32 kAccruedInvalid = 0x80;
constexpr u32 kAccruedOverflow = 0x40;
constexpr u32 kAccruedUnderflow = 0x20;
constexpr u32 kAccruedDivide = 0x10;
constexpr u32 kAccruedInexact = 0x08;

// The operations of a command word that are not functions of the support
// software. From 0x40 on they are the ones that round to single, and with
// kToDouble as well to double, whatever FPCR says.
constexpr u32 kMove = 0x00;
constexpr u32 kInt = 0x01;
constexpr u32 kIntrz = 0x03;
constexpr u32 kSqrt = 0x04;
constexpr u32 kAbs = 0x18;
constexpr u32 kNeg = 0x1A;
constexpr u32 kGetexp = 0x1E;
constexpr u32 kGetman = 0x1F;
constexpr u32 kDiv = 0x20;
constexpr u32 kMod = 0x21;
constexpr u32 kAdd = 0x22;
constexpr u32 kMul = 0x23;
constexpr u32 kSgldiv = 0x24;
constexpr u32 kRem = 0x25;
constexpr u32 kScale = 0x26;
constexpr u32 kSglmul = 0x27;
constexpr u32 kSub = 0x28;
constexpr u32 kSincos = 0x30;
constexpr u32 kCmp = 0x38;
constexpr u32 kTst = 0x3A;
constexpr u32 kForced = 0x40;
constexpr u32 kToDouble = 0x04;

Rounding rounding_of(const FpuState& f) {
    switch ((f.fpcr >> 4) & 3) {
    case 0: return Rounding::Nearest;
    case 1: return Rounding::Zero;
    case 2: return Rounding::Down;
    default: return Rounding::Up;
    }
}

Precision precision_of(const FpuState& f) {
    switch ((f.fpcr >> 6) & 3) {
    case 1: return kSingle;
    case 2: return kDouble;
    default: return kExtended;
    }
}

u32 conditions_of(const Number& n) {
    const u32 sign = n.negative ? kNegative : 0;
    switch (n.kind) {
    case Kind::Zero: return sign | kZero;
    case Kind::Infinity: return sign | kInfinite;
    case Kind::Nan: return sign | kUnordered;
    default: return sign;
    }
}

// The vector of the exception FPCR has enabled among those in status, the one
// that goes first; 0 for none. An overflow is inexact too, for a program that
// has only that enabled.
u32 enabled_vector(u32 status, u32 fpcr) {
    const u32 enabled = (status | ((status & kOvfl) != 0 ? kInex2 : 0)) & fpcr;
    if ((enabled & kSnan) != 0) {
        return 54;
    }
    if ((enabled & kOperr) != 0) {
        return 52;
    }
    if ((enabled & kOvfl) != 0) {
        return 53;
    }
    if ((enabled & kUnfl) != 0) {
        return 51;
    }
    if ((enabled & kDz) != 0) {
        return 50;
    }
    return (enabled & (kInex2 | kInex1)) != 0 ? 49 : 0;
}

// Puts the exceptions of an instruction in FPSR, in place of the last one's
// and on top of the accrued ones.
void set_status(FpuState& f, u32 status) {
    u32 accrued = 0;
    if ((status & (kBsun | kSnan | kOperr)) != 0) {
        accrued |= kAccruedInvalid;
    }
    if ((status & kOvfl) != 0) {
        accrued |= kAccruedOverflow;
    }
    if ((status & kUnfl) != 0 && (status & kInex2) != 0) {
        accrued |= kAccruedUnderflow;
    }
    if ((status & kDz) != 0) {
        accrued |= kAccruedDivide;
    }
    if ((status & (kInex1 | kInex2 | kOvfl)) != 0) {
        accrued |= kAccruedInexact;
    }
    f.fpsr = (f.fpsr & ~kExceptions) | status | accrued;
}

Number number_at(FloatFormat format, const u32* operand, Rounding mode, u32& status) {
    switch (format) {
    case FloatFormat::Long: return from_integer(static_cast<i32>(operand[0]));
    case FloatFormat::Word: return from_integer(static_cast<i16>(operand[0]));
    case FloatFormat::Byte: return from_integer(static_cast<i8>(operand[0]));
    case FloatFormat::Single: return from_single(operand[0]);
    case FloatFormat::Double:
        return from_double(static_cast<u64>(operand[0]) << 32 | operand[1]);
    case FloatFormat::Packed: return from_decimal(operand, mode, status);
    default: return from_register(FpuRegister{{operand[0], operand[1], operand[2]}});
    }
}

Number quieted(Number n, u32& status) {
    if (signalling(n)) {
        status |= kSnan;
        n.mantissa |= kQuietBit;
    }
    return n;
}

// The NaN an operation with one gives: the destination's if both are.
Number nan_of(const Number& source, const Number& destination, u32& status) {
    const Number from_source = quieted(source, status);
    const Number from_destination = quieted(destination, status);
    return destination.kind == Kind::Nan ? from_destination : from_source;
}

Result settled(const Number& n) {
    return Result{true, n, {}};
}
Result rounded(const Exact& e) {
    return Result{false, {}, e};
}
Result invalid(u32& status) {
    status |= kOperr;
    return settled(made_nan());
}

// The number as it is but for the rounding every result has.
Result same(const Number& n) {
    return n.kind == Kind::Finite ? rounded(exact(n)) : settled(n);
}

Result sum(const Number& a, const Number& b, Rounding mode, u32& status) {
    if (a.kind == Kind::Infinity || b.kind == Kind::Infinity) {
        if (a.kind == b.kind && a.negative != b.negative) {
            return invalid(status);
        }
        return settled(a.kind == Kind::Infinity ? a : b);
    }
    if (a.kind == Kind::Zero && b.kind == Kind::Zero) {
        return settled(zero(a.negative == b.negative ? a.negative : mode == Rounding::Down));
    }
    if (a.kind == Kind::Zero || b.kind == Kind::Zero) {
        return same(a.kind == Kind::Zero ? b : a);
    }
    return rounded(add(a, b, mode));
}

Result product(const Number& a, const Number& b, u32& status) {
    const bool negative = a.negative != b.negative;
    if (a.kind == Kind::Infinity || b.kind == Kind::Infinity) {
        return a.kind == Kind::Zero || b.kind == Kind::Zero ? invalid(status)
                                                            : settled(infinity(negative));
    }
    if (a.kind == Kind::Zero || b.kind == Kind::Zero) {
        return settled(zero(negative));
    }
    return rounded(multiply(a, b));
}

Result ratio(const Number& a, const Number& b, u32& status) {
    const bool negative = a.negative != b.negative;
    if (a.kind == b.kind && a.kind != Kind::Finite) {
        return invalid(status);
    }
    if (a.kind == Kind::Infinity) {
        return settled(infinity(negative));
    }
    if (a.kind == Kind::Zero || b.kind == Kind::Infinity) {
        return settled(zero(negative));
    }
    if (b.kind == Kind::Zero) {
        status |= kDz;
        return settled(infinity(negative));
    }
    return rounded(divide(a, b));
}

Number cut_to_single(Number n) {
    if (n.kind == Kind::Finite) {
        n.mantissa &= ~u64{0} << 40;
    }
    return n;
}

Result scaled(const Number& n, const Number& by, u32& status) {
    if (by.kind == Kind::Infinity) {
        return invalid(status);
    }
    if (n.kind != Kind::Finite || by.kind == Kind::Zero) {
        return same(n);
    }
    // More than this takes any number out of range.
    constexpr u64 kFar = 0x10000;
    u32 ignored = 0;
    const u64 size = round_to_integer(by, Rounding::Zero, ignored);
    const i32 power = static_cast<i32>(size < kFar ? size : kFar);
    Exact e = exact(n);
    e.exponent += by.negative ? -power : power;
    return rounded(e);
}

Result whole(const Number& n, Rounding mode, u32& status) {
    if (n.kind != Kind::Finite || n.exponent >= 63) {
        return same(n);
    }
    const u64 size = round_to_integer(n, mode, status);
    return size == 0 ? settled(zero(n.negative)) : same(finite(n.negative, 63, size));
}

Result leftover(FpuState& f, const Number& a, const Number& b, bool to_nearest, u32& status) {
    if (a.kind == Kind::Infinity || b.kind == Kind::Zero) {
        return invalid(status);
    }
    u32 quotient = a.negative != b.negative ? 0x80 : 0;
    Number rest = a;
    if (a.kind == Kind::Finite && b.kind == Kind::Finite) {
        rest = remainder(a, b, to_nearest, quotient);
    }
    f.fpsr = (f.fpsr & ~kQuotient) | quotient << 16;
    return same(rest);
}

// The result of an operation on numbers of which none is a NaN.
Result result_of(FpuState& f, u32 operation, const Number& source, const Number& destination,
                 Rounding mode, u32& status) {
    switch (operation) {
    case kMove: return same(source);
    case kAbs: {
        Number n = source;
        n.negative = false;
        return same(n);
    }
    case kNeg: {
        Number n = source;
        n.negative = !n.negative;
        return same(n);
    }
    case kInt: return whole(source, mode, status);
    case kIntrz: return whole(source, Rounding::Zero, status);
    case kSqrt:
        if (source.kind == Kind::Zero || (source.kind == Kind::Infinity && !source.negative)) {
            return settled(source);
        }
        return source.negative ? invalid(status) : rounded(square_root(source));
    case kGetexp:
    case kGetman:
        if (source.kind != Kind::Finite) {
            return source.kind == Kind::Zero ? settled(source) : invalid(status);
        }
        return same(operation == kGetexp
                        ? from_integer(source.exponent)
                        : Number{Kind::Finite, source.negative, 0, source.mantissa});
    case kAdd: return sum(destination, source, mode, status);
    case kSub: {
        Number n = source;
        n.negative = !n.negative;
        return sum(destination, n, mode, status);
    }
    case kMul: return product(destination, source, status);
    case kDiv: return ratio(destination, source, status);
    case kSglmul: return product(cut_to_single(destination), cut_to_single(source), status);
    case kSgldiv: return ratio(cut_to_single(destination), cut_to_single(source), status);
    case kMod: return leftover(f, destination, source, false, status);
    case kRem: return leftover(f, destination, source, true, status);
    case kScale: return scaled(destination, source, status);
    default: return evaluate(static_cast<Function>(operation), source, status);
    }
}

bool takes_two(u32 operation) {
    return (operation >= kDiv && operation <= kSub) || operation == kCmp;
}

// FCMP's condition codes: destination against source. Equal numbers have the
// sign of the destination, and an infinite one is not told apart.
u32 compared(const Number& destination, const Number& source) {
    const auto order = [](const Number& n) {
        // The size of a number: its kind first, then its exponent.
        return n.kind == Kind::Zero ? -1 : (n.kind == Kind::Finite ? 0 : 1);
    };
    const u32 sign = destination.negative ? kNegative : 0;
    const bool zeros = destination.kind == Kind::Zero && source.kind == Kind::Zero;
    if (!zeros && destination.negative != source.negative) {
        // A zero has no side of its own.
        if (destination.kind == Kind::Zero) {
            return source.negative ? 0 : kNegative;
        }
        return sign;
    }
    i32 larger = order(destination) - order(source);
    if (larger == 0 && destination.kind == Kind::Finite) {
        larger = destination.exponent - source.exponent;
        if (larger == 0 && destination.mantissa != source.mantissa) {
            larger = destination.mantissa > source.mantissa ? 1 : -1;
        }
    }
    if (larger == 0) {
        return sign | kZero;
    }
    return (larger > 0) == destination.negative ? kNegative : 0;
}

// The three bits that say in a frame what an operand is.
u32 tag_of(const Number& n, const FpuRegister& r) {
    switch (n.kind) {
    case Kind::Zero: return 1;
    case Kind::Infinity: return 2;
    case Kind::Nan: return 3;
    default: return (r.word[1] & 0x80000000) == 0 ? 4 : 0;
    }
}

void note_exception(FpuState& f, u32 vector, u32 command, const FpuRegister& source,
                    const FpuRegister& destination) {
    f.pending = vector;
    f.command = command;
    f.source = source;
    f.destination = destination;
}

Number finish(const Result& r, const Precision& p, Rounding mode, u32& status) {
    return r.settled ? r.number : round(r.exact, p, mode, status);
}

}

void start(FpuState& f) {
    if (f.used != 0) {
        return;
    }
    f.used = 1;
    for (FpuRegister& r : f.r) {
        r = to_register(made_nan());
    }
}

void operate(FpuState& f, u32 command, const u32* operand, u32 pc) {
    start(f);
    f.fpiar = pc;
    const FloatCommand c = float_command(static_cast<u16>(command));
    const Rounding mode = rounding_of(f);
    Precision precision = precision_of(f);
    u32 status = 0;
    if (c.constant) {
        const Number n = finish(rom_constant(c.operation), precision, mode, status);
        f.r[c.reg] = to_register(n);
        f.fpsr = (f.fpsr & ~kConditions) | conditions_of(n);
        set_status(f, status);
        if (const u32 vector = enabled_vector(status, f.fpcr); vector != 0) {
            note_exception(f, vector, command, f.r[c.reg], f.r[c.reg]);
        }
        return;
    }

    u32 operation = c.operation;
    if (operation >= kForced) {
        precision = (operation & kToDouble) != 0 ? kDouble : kSingle;
        operation &= ~(kForced | kToDouble);
        if (operation == kInt) {
            operation = kSqrt;  // which alone has its number changed
        }
    } else if (operation == kSglmul || operation == kSgldiv) {
        precision = kSingleMantissa;
    }

    const Number source = c.from_ea ? number_at(c.format, operand, mode, status)
                                    : from_register(f.r[c.source]);
    const Number destination = from_register(f.r[c.reg]);
    const bool two = takes_two(operation);
    const FpuRegister source_was = c.from_ea ? to_register(source) : f.r[c.source];
    const FpuRegister destination_was = f.r[c.reg];

    Number result{};
    Number cosine{};
    const bool sincos = operation >= kSincos && operation < kSincos + 8;
    const bool unordered =
        source.kind == Kind::Nan || (two && destination.kind == Kind::Nan);
    if (unordered) {
        result = two ? nan_of(source, destination, status) : quieted(source, status);
        cosine = result;
    } else if (sincos) {
        const SineCosine both = sine_and_cosine(source, status);
        cosine = finish(both.cosine, precision, mode, status);
        result = finish(both.sine, precision, mode, status);
    } else if (operation != kCmp && operation != kTst) {
        result = finish(result_of(f, operation, source, destination, mode, status), precision,
                        mode, status);
    }

    const u32 vector = enabled_vector(status, f.fpcr);
    u32 conditions = 0;
    if (operation == kCmp && !unordered) {
        conditions = compared(destination, source);
    } else {
        conditions = conditions_of(operation == kTst && !unordered ? source : result);
    }
    f.fpsr = (f.fpsr & ~kConditions) | conditions;
    set_status(f, status);
    // An invalid operation or a division by zero whose exception is taken
    // leaves the register for the program to set.
    const bool kept = vector == 54 || vector == 52 || vector == 50;
    if (operation != kCmp && operation != kTst && !kept) {
        if (sincos) {
            f.r[operation & 7] = to_register(cosine);
        }
        f.r[c.reg] = to_register(result);
    }
    if (vector != 0) {
        note_exception(f, vector, command, source_was, destination_was);
    }
}

void store(FpuState& f, u32 command, u32 k, u32* operand, u32 pc) {
    start(f);
    f.fpiar = pc;
    const FloatCommand c = float_command(static_cast<u16>(command));
    const Rounding mode = rounding_of(f);
    const FpuRegister was = f.r[c.reg];
    u32 status = 0;
    const Number n = quieted(from_register(was), status);
    const auto to_format = [&](const Precision& p) {
        return n.kind == Kind::Finite ? round(exact(n), p, mode, status) : n;
    };
    const auto integer = [&](u32 bits) {
        const u64 most = (u64{1} << (bits - 1)) - (n.negative ? 0 : 1);
        if (n.kind == Kind::Nan) {
            status |= (status & kSnan) != 0 ? 0 : kOperr;
            return static_cast<u32>(n.mantissa >> (64 - bits));
        }
        u32 inexact = 0;
        u64 size = round_to_integer(n, mode, inexact);
        if (n.kind == Kind::Infinity || size > most) {
            status |= kOperr;
            size = most;
        } else {
            status |= inexact;
        }
        return static_cast<u32>(n.negative ? 0 - size : size);
    };
    switch (c.format) {
    case FloatFormat::Long: operand[0] = integer(32); break;
    case FloatFormat::Word: operand[0] = integer(16); break;
    case FloatFormat::Byte: operand[0] = integer(8); break;
    case FloatFormat::Single: operand[0] = to_single(to_format(kSingle)); break;
    case FloatFormat::Double: {
        const u64 bits = to_double(to_format(kDouble));
        operand[0] = static_cast<u32>(bits >> 32);
        operand[1] = static_cast<u32>(bits);
        break;
    }
    case FloatFormat::Extended: {
        const FpuRegister r = to_register(n);
        operand[0] = r.word[0];
        operand[1] = r.word[1];
        operand[2] = r.word[2];
        break;
    }
    default:
        // The k-factor is a signed number of seven bits.
        to_decimal(n, static_cast<i32>((k & 0x7F) ^ 0x40) - 0x40, mode, operand, status);
        break;
    }
    set_status(f, status);
    if (const u32 vector = enabled_vector(status, f.fpcr); vector != 0) {
        note_exception(f, vector, command, was, was);
    }
}

Condition condition(FpuState& f, u32 predicate, u32 pc) {
    const bool unordered = (f.fpsr & kUnordered) != 0;
    if ((predicate & 0x10) != 0 && unordered) {
        f.fpsr |= kBsun | kAccruedInvalid;
        if ((f.fpcr & kBsun) != 0) {
            f.fpiar = pc;
            return Condition::Unordered;
        }
    }
    const bool negative = (f.fpsr & kNegative) != 0;
    const bool equal = (f.fpsr & kZero) != 0;
    // The first eight predicates; the next eight are their opposites, in the
    // other order.
    const u32 which = predicate & 15;
    bool holds = false;
    switch (which < 8 ? which : 15 - which) {
    case 1: holds = equal; break;                               // EQ
    case 2: holds = !(unordered || equal || negative); break;   // OGT
    case 3: holds = equal || !(unordered || negative); break;   // OGE
    case 4: holds = negative && !(unordered || equal); break;   // OLT
    case 5: holds = equal || (negative && !unordered); break;   // OLE
    case 6: holds = !(unordered || equal); break;               // OGL
    case 7: holds = !unordered; break;                          // OR
    default: break;                                             // F
    }
    return holds != (which >= 8) ? Condition::True : Condition::False;
}

// The frames, of version $41: idle, and the one for an instruction with an
// exception, 48 bytes after its first long. A 68040 also has one of 96, for
// an exception of its write-back stage, which RESTORE takes too.
constexpr u32 kIdleFrame = 0x41000000;
constexpr u32 kExceptionFrame = 0x41300000;
constexpr u32 kBusyFrame = 0x41600000;
constexpr u32 kFrameKind = 0xFFFF0000;
// The longs of an exception frame; a busy frame has the same 12 longs last.
constexpr u32 kFrameLongs = 13;
constexpr u32 kBusyLongs = 25;
constexpr u32 kSourceTag = 3;
constexpr u32 kCommand = 4;
constexpr u32 kDestinationTag = 5;
constexpr u32 kFlags = 6;
constexpr u32 kDestination = 7;
constexpr u32 kSource = 10;
constexpr u32 kFlagE1 = 1u << 26;
constexpr u32 kFlagE3 = 1u << 25;
constexpr u32 kFlagT = 1u << 20;

u32 save(FpuState& f, u32* longs) {
    if (f.used == 0) {
        longs[0] = 0;
        return 1;
    }
    if (f.pending == 0) {
        longs[0] = kIdleFrame;
        return 1;
    }
    for (u32 i = 0; i < kFrameLongs; ++i) {
        longs[i] = 0;
    }
    longs[0] = kExceptionFrame;
    // FSQRT has another number inside the unit.
    const bool store = (f.command >> 13) == 3;
    const u32 command = !store && (f.command & 0x7F) == kSqrt ? f.command | 1 : f.command;
    longs[kCommand] = command << 16;
    longs[kFlags] = kFlagE1 | (store ? kFlagT : 0);
    longs[kSourceTag] = tag_of(from_register(f.source), f.source) << 29;
    longs[kDestinationTag] = tag_of(from_register(f.destination), f.destination) << 29;
    for (u32 i = 0; i < 3; ++i) {
        longs[kDestination + i] = f.destination.word[i];
        longs[kSource + i] = f.source.word[i];
    }
    f.pending = 0;
    return kFrameLongs;
}

u32 frame_longs(u32 first) {
    if ((first & 0xFF000000) == 0) {
        return 1;
    }
    switch (first & kFrameKind) {
    case kIdleFrame: return 1;
    case kExceptionFrame: return kFrameLongs;
    case kBusyFrame: return kBusyLongs;
    default: return 0;
    }
}

void restore(FpuState& f, const u32* longs) {
    if ((longs[0] & 0xFF000000) == 0) {
        f = FpuState{};
        return;
    }
    start(f);
    f.pending = 0;
    const u32 count = frame_longs(longs[0]);
    if (count == 1) {
        return;
    }
    const u32* const last = longs + (count - kFrameLongs);
    if ((last[kFlags] & (kFlagE1 | kFlagE3)) == 0) {
        return;
    }
    const auto taken = [&](u32 at) {
        return FpuRegister{{last[at] & 0xFFFF0000, last[at + 1], last[at + 2]}};
    };
    note_exception(f, enabled_vector(f.fpsr & kExceptions, f.fpcr), last[kCommand] >> 16,
                   taken(kSource), taken(kDestination));
}

}
