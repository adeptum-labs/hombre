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

#include "../common/high_figures.hpp"
#include "../common/high_pool.hpp"
#include "../common/types.hpp"

namespace hombre {

class HighStore;
class PhysAllocator;

// Claims every whole free 2 MiB block left after the guest, keeping
// keep_pages for the kernel (as many below 4 GiB) plus a margin, as the
// high pool, and logs its size. False, with nothing claimed, when less than
// 64 MiB would be in it.
bool high_memory_claim(PhysAllocator& pages, u64 keep_pages);

// The pool, or null when there is none.
HighPool* high_pool();

// The store RAM: keeps its files in, over the pool; null without a pool.
HighStore* high_memory_ram_store();

// The figures of the memory past the guest, private memory left out; all 0
// without a pool.
void high_memory_figures(HighFigures& out);

}
