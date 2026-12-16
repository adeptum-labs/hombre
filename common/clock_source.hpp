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

#include "types.hpp"

namespace hombre::clock_source {

inline constexpr u64 kPmTimerHz = 3579545;
inline constexpr u64 kHpetMaxPeriodFs = 100000000;

enum class Source : u8 { None, Pit, Hpet, PmTimer, Cpuid };

constexpr const char* name(Source s) {
    switch (s) {
    case Source::None:
        return "none";
    case Source::Pit:
        return "pit";
    case Source::Hpet:
        return "hpet";
    case Source::PmTimer:
        return "pm timer";
    case Source::Cpuid:
        return "cpuid";
    }
    return "none";
}

// The HPET's rate in Hz from its GCAP_ID register's period in femtoseconds,
// 0 for a period the HPET specification does not allow.
constexpr u64 hpet_hz(u64 capabilities) {
    const u64 period = capabilities >> 32;
    if (period == 0 || period > kHpetMaxPeriodFs) {
        return 0;
    }
    return (1000000000000000ull + period / 2) / period;
}

constexpr bool hpet_counter_64bit(u64 capabilities) {
    return (capabilities & (u64{1} << 13)) != 0;
}

constexpr u32 pm_timer_delta(u32 earlier, u32 later, bool counter_32bit) {
    const u32 delta = later - earlier;
    return counter_32bit ? delta : (delta & 0xFFFFFFu);
}

// The TSC rate in kHz for `tsc_delta` cycles over `reference_ticks` ticks of
// a `reference_hz` clock, rounded to the nearest kHz.
constexpr u64 tsc_khz_from_reference(u64 reference_ticks, u64 reference_hz, u64 tsc_delta) {
    if (reference_ticks == 0) {
        return 0;
    }
    // In 64 bits: the product holds for a measurement of many seconds, and the
    // kernel has no 128-bit division.
    return (tsc_delta * reference_hz + reference_ticks * 500) / (reference_ticks * 1000);
}

// The TSC rate in kHz the CPU reports through CPUID leaves 0x15 and 0x16.
constexpr u64 tsc_khz_from_cpuid(u32 family, u32 model, u32 max_leaf, u32 eax15, u32 ebx15,
                                 u32 ecx15, u32 eax16) {
    if (max_leaf < 0x15 || eax15 == 0 || ebx15 == 0) {
        return 0;
    }
    u64 crystal = ecx15;
    if (crystal == 0 && family == 6) {
        switch (model) {
        case 0x4E:
        case 0x5E:
        case 0x8E:
        case 0x9E:
            crystal = 24000000;
            break;
        case 0x5F:
            crystal = 25000000;
            break;
        case 0x5C:
            crystal = 19200000;
            break;
        default:
            break;
        }
    }
    if (crystal == 0) {
        if (max_leaf < 0x16 || eax16 == 0) {
            return 0;
        }
        crystal = u64{eax16 & 0xFFFFu} * 1000000 * eax15 / ebx15;
    }
    if (crystal == 0) {
        return 0;
    }
    const u64 denominator = u64{eax15} * 1000;
    return (crystal * ebx15 + denominator / 2) / denominator;
}

}
