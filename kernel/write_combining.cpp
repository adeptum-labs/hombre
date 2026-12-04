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


#include "write_combining.hpp"

#include "../common/serial.hpp"
#include "../common/spin_lock.hpp"
#include "../common/write_combining.hpp"

namespace hombre {

namespace {

constexpr u32 kMsrPat = 0x277;
constexpr u32 kCpuidPat = 1u << 16;

bool has_pat() {
    u32 eax = 1;
    u32 ebx = 0;
    u32 ecx = 0;
    u32 edx = 0;
    asm volatile("cpuid" : "+a"(eax), "=b"(ebx), "+c"(ecx), "=d"(edx));
    return (edx & kCpuidPat) != 0;
}

u64 read_pat() {
    u32 low = 0;
    u32 high = 0;
    asm volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(kMsrPat));
    return static_cast<u64>(high) << 32 | low;
}

void write_pat(u64 value) {
    asm volatile("wrmsr"
                 :
                 : "c"(kMsrPat), "a"(static_cast<u32>(value)), "d"(static_cast<u32>(value >> 32))
                 : "memory");
}

// What the caches and the TLB hold of the old memory types goes, as a
// change of the table or of a page's type asks.
void flush_caches_and_tlb() {
    u64 cr3;
    asm volatile("wbinvd\n\tmov %%cr3, %0\n\tmov %0, %%cr3" : "=r"(cr3) : : "memory");
}

}

bool write_combining_enable() {
    if (!has_pat()) {
        return false;
    }
    const u64 pat = read_pat();
    const u64 combined = pat_with_write_combining(pat);
    if (pat == combined) {
        return true;
    }
    const u64 saved = CpuInterrupts::save();
    flush_caches_and_tlb();
    write_pat(combined);
    flush_caches_and_tlb();
    CpuInterrupts::restore(saved);
    return true;
}

void framebuffer_write_combining(const BootInfo& info, PageTables tables) {
    const u64 bytes = u64{info.fb.pitch_bytes} * info.fb.height;
    PhysRange range;
    const char* reason =
        write_combining_enable() ? framebuffer_stays_uncombined(info.fb.phys, bytes, info.regions,
                                                                info.region_count, range)
                                 : "no page attribute table";
    if (reason == nullptr) {
        const u64 saved = CpuInterrupts::save();
        // The splash may have left the framebuffer's old type in the caches.
        flush_caches_and_tlb();
        if (!tables.protect_2m(info.direct_map_base + range.start, range.end - range.start,
                               WriteThrough, 0)) {
            reason = "not on 2 MiB pages of its own";
        }
        flush_caches_and_tlb();
        CpuInterrupts::restore(saved);
    }
    if (reason != nullptr) {
        serial::write("framebuffer: write-combining off, ");
        serial::write(reason);
        serial::write("\n");
        return;
    }
    serial::write("framebuffer: write-combining, ");
    serial::write_dec((range.end - range.start) >> 20);
    serial::write(" MiB\n");
}

}
