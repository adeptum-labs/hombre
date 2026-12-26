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
#include "nothrow_array.hpp"
#include "types.hpp"

namespace hombre {

struct AcpiProcessorList {
    // The processors enabled or online capable, each APIC id once.
    NothrowArray<AcpiProcessor> processors;
    // Those there was no memory for.
    u32 lost = 0;

    u32 count() const { return processors.size(); }

    void add(const AcpiProcessor& processor) {
        if (!contains(processor.apic_id) && !processors.push_back(processor)) {
            ++lost;
        }
    }

    bool contains(u32 apic_id) const {
        for (const AcpiProcessor& processor : processors) {
            if (processor.apic_id == apic_id) {
                return true;
            }
        }
        return false;
    }
};

// The processors the firmware's MADT lists as enabled or online capable, in
// table order and each APIC id once, as many as it lists. Empty where
// acpi_count_processors() counts none.
inline AcpiProcessorList acpi_read_processors(u64 rsdp_phys, AcpiRead read) {
    AcpiProcessorList list{};
    acpi_for_each_processor(rsdp_phys, read, [&](const AcpiProcessor& processor) {
        if ((processor.flags & (acpi_detail::kEnabled | acpi_detail::kOnlineCapable)) != 0) {
            list.add(processor);
        }
    });
    return list;
}

}
