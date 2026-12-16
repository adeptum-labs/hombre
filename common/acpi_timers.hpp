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

#include "acpi_madt.hpp"

namespace hombre {

// The hardware timers the ACPI tables name, as the kernel can use them to
// measure the TSC without the 8254 PIT.
struct AcpiTimers {
    u64 hpet_base = 0;           // physical address of the HPET registers, 0: none
    u16 pm_timer_port = 0;       // I/O port of the ACPI PM timer, 0: none
    bool pm_timer_32bit = false; // FADT flag TMR_VAL_EXT
};

namespace acpi_detail {

inline constexpr u8 kSystemMemorySpace = 0;
inline constexpr u8 kSystemIoSpace = 1;

inline constexpr u32 kHpetAddressSpaceOffset = 40;
inline constexpr u32 kHpetBaseOffset = 44;
inline constexpr u32 kHpetMinBytes = 56;

inline constexpr u32 kFadtPmTimerBlockOffset = 76;
inline constexpr u32 kFadtPmTimerLengthOffset = 91;
inline constexpr u32 kFadtFlagsOffset = 112;
inline constexpr u32 kFadtTmrValExt = 1u << 8;
inline constexpr u32 kFadtHardwareReduced = 1u << 20;
inline constexpr u32 kFadtExtendedPmTimerOffset = 208;
inline constexpr u32 kFadtExtendedMinBytes = 220;

// The HPET and PM timer the two tables describe; either table may be null.
inline AcpiTimers timers_from(const u8* hpet, const u8* fadt) {
    AcpiTimers timers{};
    if (hpet != nullptr && signature_is(hpet, "HPET", 4) &&
        load_u32(hpet + 4) >= kHpetMinBytes &&
        hpet[kHpetAddressSpaceOffset] == kSystemMemorySpace) {
        timers.hpet_base = load_u64(hpet + kHpetBaseOffset);
    }
    if (fadt == nullptr || !signature_is(fadt, "FACP", 4)) {
        return timers;
    }
    const u32 length = load_u32(fadt + 4);
    if (length < kFadtFlagsOffset + 4) {
        return timers;
    }
    const u32 flags = load_u32(fadt + kFadtFlagsOffset);
    if ((flags & kFadtHardwareReduced) != 0) {
        return timers;
    }
    const bool extended = (flags & kFadtTmrValExt) != 0;
    if (length >= kFadtExtendedMinBytes) {
        const u8 space = fadt[kFadtExtendedPmTimerOffset];
        const u64 address = load_u64(fadt + kFadtExtendedPmTimerOffset + 4);
        if (space == kSystemIoSpace && address != 0 && address <= 0xFFFF) {
            timers.pm_timer_port = static_cast<u16>(address);
            timers.pm_timer_32bit = extended;
            return timers;
        }
    }
    if (length >= kFadtPmTimerLengthOffset + 1) {
        const u32 block = load_u32(fadt + kFadtPmTimerBlockOffset);
        if (block != 0 && block <= 0xFFFF && fadt[kFadtPmTimerLengthOffset] == 4) {
            timers.pm_timer_port = static_cast<u16>(block);
            timers.pm_timer_32bit = extended;
        }
    }
    return timers;
}

}

// The HPET and the ACPI PM timer the ACPI tables name, read through the XSDT
// or, without it, the RSDT. Empty when there is no RSDP or the tables fail
// their lengths or checksums.
inline AcpiTimers acpi_read_timers(u64 rsdp_phys, AcpiRead read) {
    AcpiTimers timers{};
    acpi_detail::Root root{};
    if (rsdp_phys == 0 || read == nullptr || !acpi_detail::read_root(rsdp_phys, read, root)) {
        return timers;
    }
    auto find = [&](const char* signature) {
        const u8* table = root.xsdt != 0
                              ? acpi_detail::find_listed(root.xsdt, true, read, signature)
                              : nullptr;
        if (table == nullptr && root.rsdt != 0) {
            table = acpi_detail::find_listed(root.rsdt, false, read, signature);
        }
        return table;
    };
    return acpi_detail::timers_from(find("HPET"), find("FACP"));
}

}
