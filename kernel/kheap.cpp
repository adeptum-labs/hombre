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

#include "kheap.hpp"

#include "../common/heap.hpp"
#include "../common/serial.hpp"
#include "../common/spin_lock.hpp"
#include "panic.hpp"
#include "percpu.hpp"

#include <new>

namespace hombre {

namespace {

constexpr u64 page_size = 4096;

struct PageSource {
    PhysAllocator* pages = nullptr;
    u64 direct_map_base = 0;
    // Pages a growth leaves free, set under the heap's lock for the
    // allocation that grows it.
    u64 floor_pages = 0;
};

// Constant initialised, so they need no constructor run.
constinit PageSource page_source;
constinit Heap heap;
// Interrupt code allocates and frees nothing. The page allocator's lock is
// taken inside this one when the heap grows.
constinit IrqSpinLock<> heap_lock;

void* grow(void* ctx, usize min_bytes, usize& got_bytes) {
    const PageSource& source = *static_cast<const PageSource*>(ctx);
    const u64 count = (min_bytes + page_size - 1) / page_size;
    // Not cleared: this runs with interrupts off, and the heap promises no
    // block that is zeroed.
    const u64 phys = source.pages == nullptr
                         ? 0
                         : source.pages->alloc_pages_unzeroed_above_floor(count,
                                                                           source.floor_pages);
    if (phys == 0) {
        return nullptr;
    }
    got_bytes = count * page_size;
    return reinterpret_cast<void*>(source.direct_map_base + phys);
}

void* alloc_above(usize bytes, usize align, u64 floor_pages) {
    const u64 saved = heap_lock.lock(this_cpu().cpu_id);
    page_source.floor_pages = floor_pages;
    void* block = heap.alloc(bytes, align);
    page_source.floor_pages = 0;
    heap_lock.unlock(saved);
    return block;
}

// For the callers that cope with nullptr: they stop at the floor.
void* try_alloc(usize bytes, usize align = Heap::default_align) {
    return alloc_above(bytes, align, kKernelFloorPages);
}

void release(void* block) {
    const u64 saved = heap_lock.lock(this_cpu().cpu_id);
    heap.free(block);
    heap_lock.unlock(saved);
}

[[noreturn]] void out_of_memory() {
    panic_begin();
    serial::write("kernel: out of heap memory\n");
    panic();
}

// For the callers that do not: they may use the floor too.
void* must_alloc(usize bytes, usize align = Heap::default_align) {
    void* block = alloc_above(bytes, align, 0);
    if (block == nullptr) {
        out_of_memory();
    }
    return block;
}

usize as_bytes(std::align_val_t align) {
    return static_cast<usize>(align);
}

}

void kheap_init(PhysAllocator& pages, u64 direct_map_base) {
    page_source = {&pages, direct_map_base};
    heap.init(&grow, &page_source);
}

usize kheap_bytes_in_use() { return heap.bytes_in_use(); }

usize kheap_arena_bytes() { return heap.arena_bytes(); }

u64 kheap_bytes_left() {
    const u64 pages = page_source.pages == nullptr ? 0 : page_source.pages->free_page_count();
    const u64 spare = pages > kKernelFloorPages ? (pages - kKernelFloorPages) * page_size : 0;
    const u64 saved = heap_lock.lock(this_cpu().cpu_id);
    const u64 left = heap.bytes_left(spare);
    heap_lock.unlock(saved);
    return left;
}

}

using namespace hombre;

void* operator new(std::size_t bytes) { return must_alloc(bytes); }
void* operator new[](std::size_t bytes) { return must_alloc(bytes); }
void* operator new(std::size_t bytes, std::align_val_t align) {
    return must_alloc(bytes, as_bytes(align));
}
void* operator new[](std::size_t bytes, std::align_val_t align) {
    return must_alloc(bytes, as_bytes(align));
}

void* operator new(std::size_t bytes, const std::nothrow_t&) noexcept { return try_alloc(bytes); }
void* operator new[](std::size_t bytes, const std::nothrow_t&) noexcept { return try_alloc(bytes); }
void* operator new(std::size_t bytes, std::align_val_t align, const std::nothrow_t&) noexcept {
    return try_alloc(bytes, as_bytes(align));
}
void* operator new[](std::size_t bytes, std::align_val_t align, const std::nothrow_t&) noexcept {
    return try_alloc(bytes, as_bytes(align));
}

void operator delete(void* ptr) noexcept { release(ptr); }
void operator delete[](void* ptr) noexcept { release(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { release(ptr); }
void operator delete[](void* ptr, std::size_t) noexcept { release(ptr); }
void operator delete(void* ptr, std::align_val_t) noexcept { release(ptr); }
void operator delete[](void* ptr, std::align_val_t) noexcept { release(ptr); }
void operator delete(void* ptr, std::size_t, std::align_val_t) noexcept { release(ptr); }
void operator delete[](void* ptr, std::size_t, std::align_val_t) noexcept { release(ptr); }

void operator delete(void* ptr, const std::nothrow_t&) noexcept { release(ptr); }
void operator delete[](void* ptr, const std::nothrow_t&) noexcept { release(ptr); }
void operator delete(void* ptr, std::align_val_t, const std::nothrow_t&) noexcept {
    release(ptr);
}
void operator delete[](void* ptr, std::align_val_t, const std::nothrow_t&) noexcept {
    release(ptr);
}
