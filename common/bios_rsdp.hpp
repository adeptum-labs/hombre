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
#include "types.hpp"

namespace hombre {

// Finds the ACPI RSDP the way the ACPI specification says a PC BIOS leaves
// it: on a 16-byte boundary in the first KiB of the extended BIOS data
// area, whose segment the word at 0x40E holds, or in the BIOS area from
// 0xE0000 to 0xFFFFF. A candidate needs the "RSD PTR " signature and a
// valid checksum over its first 20 bytes, and from revision 2 on a valid
// checksum over its whole length too. A revision 2 RSDP, which names the
// XSDT, is preferred over an older one found first. Returns its physical
// address, or 0.

namespace bios_rsdp_detail {

inline bool valid_at(u64 phys, AcpiRead read) {
    using namespace acpi_detail;

    const u8* rsdp = read(phys, kRsdpBytes);
    if (rsdp == nullptr || !signature_is(rsdp, "RSD PTR ", 8) ||
        !checksum_holds(rsdp, kRsdpBytes)) {
        return false;
    }
    if (rsdp[15] < 2) {
        return true;
    }
    const u8* extended = read(phys, kRsdpExtendedBytes);
    if (extended == nullptr) {
        return false;
    }
    const u32 length = load_u32(extended + 20);
    if (length < kRsdpExtendedBytes || length > 1024) {
        return false;
    }
    const u8* whole = read(phys, length);
    return whole != nullptr && checksum_holds(whole, length);
}

// Scans the RSDPs that start in [start, end) and keeps the first valid RSDP in `first` and the
// first of revision 2 or later in `extended`.
inline void scan(u64 start, u64 end, AcpiRead read, u64& first, u64& extended) {
    for (u64 phys = start; phys < end; phys += 16) {
        if (!valid_at(phys, read)) {
            continue;
        }
        if (first == 0) {
            first = phys;
        }
        if (extended == 0 && read(phys, acpi_detail::kRsdpBytes)[15] >= 2) {
            extended = phys;
        }
    }
}

}

inline u64 bios_find_rsdp(AcpiRead read) {
    u64 first = 0;
    u64 extended = 0;
    const u8* ebda_word = read(0x40E, 2);
    if (ebda_word != nullptr) {
        const u64 ebda = static_cast<u64>(ebda_word[0] | ebda_word[1] << 8) << 4;
        // An EBDA lies below 640 KiB; anything else is no EBDA.
        if (ebda >= 0x500 && ebda < 0xA0000) {
            bios_rsdp_detail::scan(ebda, ebda + 1024, read, first, extended);
        }
    }
    bios_rsdp_detail::scan(0xE0000, 0x100000, read, first, extended);
    return extended != 0 ? extended : first;
}

}
