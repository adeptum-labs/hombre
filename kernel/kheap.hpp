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

#include "page_alloc.hpp"

namespace hombre {

// The pages that kernel allocations which may fail leave free, for those
// which may not: 16 MiB. The heap never gives pages back, and an operator
// new without nothrow halts the system when it finds none.
inline constexpr u64 kKernelFloorPages = (16ull << 20) / 4096;

// Starts the kernel heap behind operator new and delete. It grows in runs of
// pages from `pages`, reached through the direct map at direct_map_base, so
// both must outlive the kernel. Call it once, after the page allocator is
// initialised and before anything allocates; an allocation before that, or
// one that finds no memory, prints a message and halts the kernel.
void kheap_init(PhysAllocator& pages, u64 direct_map_base);

// Bytes the kernel heap holds in allocated blocks, and the bytes it has
// taken from the page allocator, for the system monitor. Both are 0 before
// kheap_init. They are read without the heap's lock, so an interrupt may ask;
// a figure may be one allocation behind.
usize kheap_bytes_in_use();
usize kheap_arena_bytes();

// Bytes that allocations which may fail can still get, in blocks that may lie
// apart: what is free in the heap and in the pages above the floor.
u64 kheap_bytes_left();

}
