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

#include "private_map.hpp"

#include "../common/core_set.hpp"
#include "../common/high_pool.hpp"
#include "../common/paging.hpp"
#include "../common/per_core.hpp"
#include "../common/serial.hpp"
#include "../common/table_memory.hpp"
#include "guest_map.hpp"
#include "kheap.hpp"
#include "page_alloc.hpp"
#include "percpu.hpp"
#include "smp.hpp"
#include "tlb.hpp"

namespace hombre {

namespace {

constexpr u32 kGuestSlot = static_cast<u32>((kGuestBase >> 39) & 511);
static_assert(kGuestSlot == 388);
// The guest's 1 GiB entries that the window uses: 2 and 3.
constexpr u32 kFirstEntry = kPrivateWindowStart >> 30;
constexpr u32 kTables = 2;
constexpr u64 kPagesPerUnit = kPrivateUnit / 4096;
constexpr u64 kTableFlags = Present | Writable;
constexpr u64 kUnitFlags = Present | Writable | NoExecute | paging_detail::entry_large;
constexpr u32 kNoCore = ~u32{0};

// A space's two PDs, and the processors that show it. Each lives in a
// block of its own from create to destroy, so a view that names it always
// names live tables. The library lock is held wherever the processors are
// changed or looked at.
struct SpaceTables {
    u64 pd[kTables]{};
    CoreSet cpus;
};

// A processor's own tables, and the tables of the space it shows.
struct View {
    u64 root = 0;
    u64* guest = nullptr;  // its table for the guest's slot
    SpaceTables* shown = nullptr;
};

constinit PhysAllocator* allocator = nullptr;
constinit HighPool* pool = nullptr;
constinit PerCore<View> views;
constinit bool ready = false;

u64* table(u64 phys) {
    return reinterpret_cast<u64*>(allocator->to_ptr(phys & paging_detail::table_addr_mask));
}

u64 alloc_table_page(void* ctx) {
    return static_cast<PhysAllocator*>(ctx)->alloc_pages(1);
}

u64* table_page_ptr(void* ctx, u64 phys) {
    return reinterpret_cast<u64*>(static_cast<PhysAllocator*>(ctx)->to_ptr(phys));
}

u64 cleared_page() {
    const u64 phys = allocator->alloc_pages(1);
    if (phys != 0) {
        __builtin_memset(table(phys), 0, 4096);
    }
    return phys;
}

u64 read_cr3() {
    u64 value;
    asm volatile("mov %%cr3, %0" : "=r"(value));
    return value;
}

void load_root(u64 root) {
    // Keeps the cache bits of CR3 as they are.
    const u64 value = root | (read_cr3() & ~paging_detail::table_addr_mask);
    asm volatile("mov %0, %%cr3" : : "r"(value) : "memory");
}

u64 window_virt(u32 unit) {
    return kGuestBase + kPrivateWindowStart + u64{unit} * kPrivateUnit;
}

SpaceTables& tables_of(void* tables) {
    return *static_cast<SpaceTables*>(tables);
}

u64& unit_entry(SpaceTables& s, u32 unit) {
    return table(s.pd[unit / 512])[unit % 512];
}

// A processor runs tasks if it is this one, or task_cores gave it a core.
bool runs_tasks(u32 cpu) {
    if (cpu == this_cpu().cpu_id) {
        return true;
    }
    const PerCpu* c = smp_cpu(cpu);
    return c != nullptr && c->core != kNoCore;
}

u64 take_block(void*) {
    return pool->take(true);
}

void give_block(void*, u64 phys) {
    pool->give(phys);
}

u32 blocks_left(void*) {
    return pool->free_blocks();
}

void give_tables(SpaceTables* s) {
    s->~SpaceTables();
    TableMemory::give(s);
}

// The PDs come only from above the kernel's floor: programs may make as
// many spaces as they like, and the floor is for allocations that cannot
// fail.
void* create(void*) {
    void* memory = TableMemory::take(sizeof(SpaceTables));
    if (memory == nullptr) {
        return nullptr;
    }
    SpaceTables* s = ::new (memory) SpaceTables{};
    if (!s->cpus.reserve(smp_cpu_count())) {
        give_tables(s);
        return nullptr;
    }
    for (u32 i = 0; i < kTables; ++i) {
        s->pd[i] = allocator->alloc_pages_above_floor(1, kKernelFloorPages);
        if (s->pd[i] == 0) {
            for (u32 j = 0; j < i; ++j) {
                allocator->free_pages(s->pd[j], 1);
            }
            give_tables(s);
            return nullptr;
        }
    }
    return s;
}

// A unit where none showed: nothing is cached for it anywhere.
void map(void*, void* tables, u32 unit, u64 phys) {
    unit_entry(tables_of(tables), unit) = phys | kUnitFlags;
}

void unmap(void*, void* tables, u32 first, u32 count) {
    SpaceTables& s = tables_of(tables);
    for (u32 unit = first; unit < first + count; ++unit) {
        unit_entry(s, unit) = 0;
    }
    if (s.cpus.any()) {
        tlb_shootdown_cpus(s.cpus, window_virt(first), u64{count} * kPagesPerUnit);
    }
}

// Every view that shows the tables is one of cpus, so none names them
// afterwards.
void destroy(void*, void* tables) {
    SpaceTables& s = tables_of(tables);
    s.cpus.for_each([](u32 cpu) {
        views[cpu].guest[kFirstEntry] = 0;
        views[cpu].guest[kFirstEntry + 1] = 0;
        views[cpu].shown = nullptr;
    });
    if (s.cpus.any()) {
        tlb_shootdown_cpus(s.cpus, window_virt(0), u64{kPrivateUnits} * kPagesPerUnit);
    }
    for (u64 pd : s.pd) {
        if (pd != 0) {
            allocator->free_pages(pd, 1);
        }
    }
    give_tables(&s);
}

// Shows the space here. A processor keeps showing the last space until
// another replaces it: tasks without one are kept out by their limit.
void install(void*, void* tables) {
    SpaceTables* s = static_cast<SpaceTables*>(tables);
    const u32 cpu = this_cpu().cpu_id;
    View& v = views[cpu];
    if (v.guest == nullptr || v.shown == s) {
        return;
    }
    if (v.shown != nullptr) {
        v.shown->cpus.put(cpu, false);
    }
    v.guest[kFirstEntry] = s->pd[0] | kTableFlags;
    v.guest[kFirstEntry + 1] = s->pd[1] | kTableFlags;
    v.shown = s;
    s->cpus.put(cpu, true);
    // Drops what this processor cached of the space it showed before.
    load_root(v.root);
}

}  // namespace

bool private_map_init(PhysAllocator& pages, HighPool& high) {
    if (ready) {
        return true;
    }
    allocator = &pages;
    pool = &high;
    const u64 root_phys = read_cr3() & paging_detail::table_addr_mask;
    const PageAllocator table_pages{&alloc_table_page, &table_page_ptr, &pages};
    PageTables tables = PageTables::adopt(table_pages, root_phys);
    if (!tables.ensure_pd(kGuestBase) || !tables.ensure_pd(kGuestBase + (1ull << 30)) ||
        !tables.fill_top_level(256, 511)) {
        serial::write("memory: no private window, no memory for its tables\n");
        return false;
    }
    const u64* root = table(root_phys);
    const u64* guest = table(root[kGuestSlot]);
    for (u32 i = kFirstEntry; i < 512; ++i) {
        if (guest[i] != 0) {
            serial::write("memory: no private window, the guest's slot is in use above 2 GiB\n");
            return false;
        }
    }
    if (!views.reserve(smp_cpu_count())) {
        serial::write("memory: no private window, no memory for its tables\n");
        return false;
    }
    u32 count = 0;
    for (u32 cpu = 0; cpu < smp_cpu_count(); ++cpu) {
        if (!runs_tasks(cpu)) {
            continue;
        }
        const u64 own_root = cleared_page();
        const u64 own_guest = cleared_page();
        if (own_root == 0 || own_guest == 0) {
            serial::write("memory: no private window, no memory for its tables\n");
            return false;
        }
        u64* r = table(own_root);
        for (u32 i = 0; i < 512; ++i) {
            r[i] = root[i];
        }
        u64* g = table(own_guest);
        g[0] = guest[0];
        g[1] = guest[1];
        r[kGuestSlot] = own_guest | (root[kGuestSlot] & ~paging_detail::table_addr_mask);
        views[cpu] = View{own_root, g, nullptr};
        ++count;
    }
    ready = true;
    private_map_enter_cpu();
    serial::write("memory: private window 1792 MiB on ");
    serial::write_dec(count);
    serial::write(count == 1 ? " processor\n" : " processors\n");
    return true;
}

void private_map_enter_cpu() {
    if (ready && views[this_cpu().cpu_id].root != 0) {
        load_root(views[this_cpu().cpu_id].root);
    }
}

PrivateHost private_map_host() {
    return PrivateHost{nullptr, &take_block, &give_block, &blocks_left, &create,
                       &map,    &unmap,      &destroy,    &install};
}

}
