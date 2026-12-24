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

#include "../../m68k/jit.hpp"
#include "../../types.hpp"

// What a gate needs: a C++ method that performs a library function runs its
// own code while the function's vector holds what it was made with, and else
// calls the vector as a 68000 caller does.
namespace hombre {

// The registers a library function takes, for C++ that calls one through
// its vector: D0 to D7 and A0 to A5. A6 is the library base.
struct LibraryCall {
    u32 d[8]{};
    u32 a[6]{};
};

enum class Reg : u8 { D0, D1, D2, D3, D4, D5, D6, D7, A0, A1, A2, A3, A4, A5 };

// A library function as 68000 code calls it.
struct FunctionDef {
    u16 lvo;  // the vector's distance below the library base
    const char* name;
    m68k::NativeFn fn;
    u8 args;
    Reg regs[11];     // the argument registers, in the gate's argument order
    bool result_d1;   // D1 is a result too
    u32 failure;      // D0 the gate gives when the call fails
    bool guest_free;  // the body starts no 68000 code
};

// A vector of a native library, filled when the library is made.
struct FunctionSlot {
    u32 vector = 0;    // the guest address, 0 before the library is made
    u32 original = 0;  // the four bytes it was made with
    mutable u8 logged = 0;  // the reasons for running the body already logged
};

// Why a patched function ran its own code instead of the patch.
enum class Bypass : u8 { NoStack, Scheduler, TooDeep, RunEnded, Count };

// How a call of a patched function went.
enum class CallState : u8 { Ran, Failed, Refused };

struct CallResult {
    CallState state;
    u32 d0;
    u32 d1;
};

// The registers of a call of F with the values.
template <const FunctionDef& F, class... A>
LibraryCall args_of(A... values) {
    static_assert(sizeof...(A) == F.args, "one value for each argument of the function");
    LibraryCall call;
    const u32 given[] = {static_cast<u32>(values)..., 0};
    for (u32 i = 0; i < sizeof...(A); ++i) {
        const u32 reg = static_cast<u32>(F.regs[i]);
        if (reg < 8) {
            call.d[reg] = given[i];
        } else {
            call.a[reg - 8] = given[i];
        }
    }
    return call;
}

}  // namespace hombre
