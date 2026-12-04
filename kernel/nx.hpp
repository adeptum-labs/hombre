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

#include "../common/types.hpp"

namespace hombre::nx {

inline constexpr u32 kExtendedFeatures = 0x80000001;
inline constexpr u32 kNxBit = 1u << 20;
// IA32_MISC_ENABLE's XD disable, bit 34, in the MSR's high dword.
inline constexpr u32 kMsrMiscEnable = 0x1A0;
inline constexpr u32 kMiscEnableXdDisable = 1u << 2;
inline constexpr u32 kMsrEfer = 0xC0000080;
inline constexpr u64 kEferNxe = 1ull << 11;

inline void cpuid(u32 leaf, u32& eax, u32& ebx, u32& ecx, u32& edx) {
    asm volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(leaf), "c"(0));
}

inline bool genuine_intel() {
    u32 eax = 0;
    u32 ebx = 0;
    u32 ecx = 0;
    u32 edx = 0;
    cpuid(0, eax, ebx, ecx, edx);
    return ebx == 0x756E6547 && edx == 0x49656E69 && ecx == 0x6C65746E;
}

inline bool extended_features(u32& edx) {
    u32 eax = 0;
    u32 ebx = 0;
    u32 ecx = 0;
    cpuid(0x80000000, eax, ebx, ecx, edx);
    if (eax < kExtendedFeatures) {
        return false;
    }
    cpuid(kExtendedFeatures, eax, ebx, ecx, edx);
    return true;
}

// Whether the CPU reports NX. A GenuineIntel whose firmware left Execute
// Disable off hides the bit in IA32_MISC_ENABLE; the disable is cleared and
// the CPU asked again. The MSR is never written when the bit is reported.
inline bool supported() {
    u32 edx = 0;
    if (extended_features(edx) && (edx & kNxBit) != 0) {
        return true;
    }
    if (!genuine_intel()) {
        return false;
    }
    u32 lo = 0;
    u32 hi = 0;
    asm volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(kMsrMiscEnable));
    if ((hi & kMiscEnableXdDisable) == 0) {
        return false;
    }
    asm volatile("wrmsr"
                 :
                 : "c"(kMsrMiscEnable), "a"(lo), "d"(hi & ~kMiscEnableXdDisable)
                 : "memory");
    if (!extended_features(edx)) {
        return false;
    }
    return (edx & kNxBit) != 0;
}

inline void enable() {
    u32 lo = 0;
    u32 hi = 0;
    asm volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(kMsrEfer));
    asm volatile("wrmsr"
                 :
                 : "c"(kMsrEfer), "a"(lo | static_cast<u32>(kEferNxe)), "d"(hi)
                 : "memory");
}

}
