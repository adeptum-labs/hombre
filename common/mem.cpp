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

// The mem* routines the compilers emit calls to. Neither the loader nor the
// kernel has a C library, so each links its own copy of this file. It is
// built with -fno-builtin (and -fno-tree-loop-distribute-patterns on GCC) so
// the loops below are not turned back into calls to themselves.

#include "types.hpp"

using hombre::u8;
using hombre::u64;
using hombre::usize;

namespace {

using unaligned_u64 = u64 __attribute__((may_alias, aligned(1)));

}

extern "C" {

void* memcpy(void* dest, const void* src, usize count) {
    u8* d = static_cast<u8*>(dest);
    const u8* s = static_cast<const u8*>(src);
    asm volatile("rep movsb" : "+D"(d), "+S"(s), "+c"(count) : : "memory");
    return dest;
}

void* memset(void* dest, int value, usize count) {
    u8* d = static_cast<u8*>(dest);
    const u8 v = static_cast<u8>(value);
    asm volatile("rep stosb" : "+D"(d), "+c"(count) : "a"(v) : "memory");
    return dest;
}

void* memmove(void* dest, const void* src, usize count) {
    u8* d = static_cast<u8*>(dest);
    const u8* s = static_cast<const u8*>(src);
    if (count == 0 || d == s) {
        return dest;
    }
    if (d < s || d >= s + count) {
        asm volatile("rep movsb" : "+D"(d), "+S"(s), "+c"(count) : : "memory");
        return dest;
    }
    // Dest lies inside the source range: copy backwards so an overlapping
    // tail is read before it is written, without setting the direction flag.
    while (count >= 8) {
        count -= 8;
        *reinterpret_cast<unaligned_u64*>(d + count) =
            *reinterpret_cast<const unaligned_u64*>(s + count);
    }
    while (count > 0) {
        --count;
        d[count] = s[count];
    }
    return dest;
}

int memcmp(const void* a, const void* b, usize count) {
    const u8* x = static_cast<const u8*>(a);
    const u8* y = static_cast<const u8*>(b);
    while (count >= 8) {
        const unaligned_u64 vx = *reinterpret_cast<const unaligned_u64*>(x);
        const unaligned_u64 vy = *reinterpret_cast<const unaligned_u64*>(y);
        if (vx != vy) {
            usize at = 0;
            while (x[at] == y[at]) {
                ++at;
            }
            return x[at] < y[at] ? -1 : 1;
        }
        x += 8;
        y += 8;
        count -= 8;
    }
    for (usize i = 0; i < count; ++i) {
        if (x[i] != y[i]) {
            return x[i] < y[i] ? -1 : 1;
        }
    }
    return 0;
}

}
