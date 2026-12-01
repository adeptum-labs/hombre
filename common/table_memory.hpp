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

#include <new>

namespace hombre {

// Where the tables that grow at run time take their memory from. take answers
// nullptr when there is none, which in the kernel the plain operator new does
// not: it panics. Host tests replace take to run out of memory on purpose.
struct TableMemory {
    static void* from_heap(usize bytes) { return ::operator new(bytes, std::nothrow_t{}); }
    static inline void* (*take)(usize bytes) = &from_heap;
    static void give(void* block) { ::operator delete(block); }
};

}
