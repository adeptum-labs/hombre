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

#include "../common/types.hpp"
#include "page_alloc.hpp"

namespace hombre {

// The window the guest's memory is reached through, at PML4 index 388,
// clear of the MMIO window (384), the translated code (385), the task stacks
// (386) and the TLB test (387). Being a window of its own, other memory can
// be mapped to follow the guest's RAM without a gap.
inline constexpr u64 kGuestBase = 0xFFFFC20000000000ull;

// Maps the first `bytes` of the runs, one after another, writable and
// no-execute at kGuestBase, and returns kGuestBase, or nullptr when a run
// is not made of whole 2 MiB pages, the runs hold too little or no page
// table can be had. Once only.
u8* guest_map(PhysAllocator& pages, const PhysRun* runs, u32 count, u64 bytes);

// Maps the 2 MiB-aligned physical range [phys, phys + bytes) write-combining
// and no-execute at kGuestBase + ram_bytes, right after the guest's RAM.
// False when the range is not aligned, the two would run past the address
// space or no page table can be had. Once only.
bool guest_map_vram(PhysAllocator& pages, u32 ram_bytes, u64 phys, u64 bytes);

}
