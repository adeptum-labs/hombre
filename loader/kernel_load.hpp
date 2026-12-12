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
#include "uefi.hpp"

namespace hombre {

struct LoadedKernel {
    u64 entry_virt;
    // The kernel window, kKernelWindowSize bytes claimed whole at window_phys.
    u64 window_phys;
    // Page-rounded physical range the segments take in it: [phys_start, phys_end).
    u64 phys_start;
    u64 phys_end;
    // KERNEL.ELF as it was read, kept in pages of its own for the kernel.
    u64 file_phys;
    u64 file_bytes;
};

// Reads \KERNEL.ELF from the volume the loader was started from, claims the
// kernel window at a free physical address and places the PT_LOAD segments
// in it, each at the window plus its physical address. The file stays in
// memory, see LoadedKernel. Every failure is logged to the serial port and
// the firmware console, and its status is returned.
EfiStatus load_kernel(EfiHandle image, EfiSystemTable* st, LoadedKernel& out);

}
