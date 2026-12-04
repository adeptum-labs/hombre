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

bool map_at(PhysAllocator& pages, u64 virt, u64 phys, u64 bytes, u64 flags) {
    u64 cr3;
    asm volatile("mov %%cr3, %0" : "=r"(cr3));
    const PageAllocator table_pages{&alloc_table_page, &table_page_ptr, &pages};
    PageTables tables = PageTables::adopt(table_pages, cr3 & 0x000FFFFFFFFFF000ull);
    // The window's addresses never held a translation, so no flush.
    return tables.map_2m(virt, phys, bytes, flags);
}

}

u8* guest_map(PhysAllocator& pages, u64 phys, u64 bytes) {
    if (!map_at(pages, kGuestBase, phys, bytes, Present | Writable | NoExecute)) {
        return nullptr;
    }
    return reinterpret_cast<u8*>(kGuestBase);
}

bool guest_map_vram(PhysAllocator& pages, u32 ram_bytes, u64 phys, u64 bytes) {
    return map_at(pages, kGuestBase + ram_bytes, phys, bytes,
                  Present | Writable | WriteThrough | NoExecute);
}

}
