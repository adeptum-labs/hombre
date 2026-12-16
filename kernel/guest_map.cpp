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

#include "guest_map.hpp"

#include "../common/paging.hpp"

namespace hombre {

namespace {

u64 alloc_table_page(void* ctx) {
    return static_cast<PhysAllocator*>(ctx)->alloc_pages(1);
}

u64* table_page_ptr(void* ctx, u64 phys) {
    return reinterpret_cast<u64*>(static_cast<PhysAllocator*>(ctx)->to_ptr(phys));
}

PageTables live_tables(PhysAllocator& pages) {
    u64 cr3;
    asm volatile("mov %%cr3, %0" : "=r"(cr3));
    const PageAllocator table_pages{&alloc_table_page, &table_page_ptr, &pages};
    return PageTables::adopt(table_pages, cr3 & 0x000FFFFFFFFFF000ull);
}

}

// The window's addresses never held a translation, so neither function
// flushes.
u8* guest_map(PhysAllocator& pages, const PhysRun* runs, u32 count, u64 bytes) {
    PageTables tables = live_tables(pages);
    if (!map_runs(tables, kGuestBase, runs, count, bytes, Present | Writable | NoExecute)) {
        return nullptr;
    }
    return reinterpret_cast<u8*>(kGuestBase);
}

bool guest_map_vram(PhysAllocator& pages, u32 ram_bytes, u64 phys, u64 bytes) {
    PageTables tables = live_tables(pages);
    return tables.map_2m(kGuestBase + ram_bytes, phys, bytes,
                         Present | Writable | WriteThrough | NoExecute);
}

}
