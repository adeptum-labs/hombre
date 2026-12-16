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

#include "high_memory.hpp"

#include "../common/high_store.hpp"
#include "../common/ram_fs.hpp"
#include "../common/serial.hpp"
#include "page_alloc.hpp"

namespace hombre {

namespace {

// What the kernel keeps past its reserve when the pool takes the rest:
// room for the heap and for buffers that grow after boot.
constexpr u64 kMarginBytes = 64ull << 20;
// Less than this past the guest is not worth a pool.
constexpr u64 kLeastBytes = 64ull << 20;
constexpr u32 kRunCapacity = 64;
constexpr u64 kPageBytes = 4096;
constexpr u64 kBlockPages = HighPool::kBlockBytes / kPageBytes;
constexpr u64 kFourGiBPage = (4ull << 30) / kPageBytes;

constinit HighPool pool;
constinit HighStore ram_store;
constinit PhysAllocator* allocator = nullptr;
constinit bool ram_store_ready = false;

u8* phys_at(void*, u64 phys) {
    return allocator->to_ptr(phys);
}

u64 store_take(void*) {
    return pool.take(false);
}

void store_give(void*, u64 phys) {
    pool.give(phys);
}

}  // namespace

bool high_memory_claim(PhysAllocator& pages, u64 keep_pages) {
    PhysRun runs[kRunCapacity];
    u32 count = 0;
    const u64 taken =
        pages.claim_high_blocks(~0ull, kBlockPages, keep_pages + kMarginBytes / kPageBytes,
                                keep_pages, kFourGiBPage, runs, kRunCapacity, count, false);
    const u64 blocks = taken / kBlockPages;
    const u64 table_pages = (blocks * sizeof(u64) + kPageBytes - 1) / kPageBytes;
    const u64 table = taken * kPageBytes >= kLeastBytes ? pages.alloc_pages(table_pages) : 0;
    if (table == 0) {
        for (u32 i = 0; i < count; ++i) {
            pages.free_pages(runs[i].phys, runs[i].pages);
        }
        serial::write("memory: no high pool, ");
        serial::write_dec((taken * kPageBytes) >> 20);
        serial::write(" MiB past the guest\n");
        return false;
    }
    allocator = &pages;
    pool.init(runs, count, reinterpret_cast<u64*>(pages.to_ptr(table)),
              static_cast<u32>(blocks), &phys_at, nullptr);
    serial::write("memory: high pool ");
    serial::write_dec(blocks * 2);
    serial::write(" MiB in ");
    serial::write_dec(count);
    serial::write(count == 1 ? " range\n" : " ranges\n");
    return true;
}

HighPool* high_pool() {
    return pool.ready() ? &pool : nullptr;
}

HighStore* high_memory_ram_store() {
    if (!pool.ready()) {
        return nullptr;
    }
    if (!ram_store_ready) {
        ram_store_ready = ram_store.init(
            HighBlockSource{nullptr, &store_take, &store_give, &phys_at}, RamFs::kMaxNodes);
    }
    return ram_store_ready ? &ram_store : nullptr;
}

}
