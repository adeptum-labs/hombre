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

#include "../common/boot_info.hpp"
#include "../common/paging.hpp"

namespace hombre {

// Makes entry 1 of the page attribute table write-combining, which a 2 MiB
// page selects with PWT alone, and returns false where the CPU has no page
// attribute table. Call it on the boot processor before the others read its
// table, and before any mapping selects entry 1.
bool write_combining_enable();

// Makes the firmware's framebuffer write-combining through the page
// attribute table, where its 2 MiB pages in the direct map hold nothing
// else; otherwise it stays as the loader mapped it. Call it once on the
// boot processor before the others start, which copy its table. Logs one
// line.
void framebuffer_write_combining(const BootInfo& info, PageTables tables);

}
