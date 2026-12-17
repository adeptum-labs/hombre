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

#include "types.hpp"

namespace hombre {

// What the PC's memory past the guest holds, in bytes; all 0 without a
// pool. The pool is free + ram_spare + ram_disk + caches + private_memory.
struct HighFigures {
    u64 pool = 0;            // every block of the pool
    u64 free = 0;            // the blocks no user holds
    u64 ram_disk = 0;        // the pages RAM: uses, its tables included
    u64 ram_spare = 0;       // free pages inside the blocks RAM: holds
    u64 caches = 0;          // the hard disks' caches
    u64 private_memory = 0;  // what programs hold of private memory
    // What the pool's users can still have.
    u64 available() const { return free + ram_spare; }
    u64 in_use() const { return pool - available(); }
};

// Where exec reads the kernel's part of the figures; read leaves
// private_memory alone.
struct HighFiguresSource {
    void* ctx = nullptr;
    void (*read)(void* ctx, HighFigures& out) = nullptr;
};

}
