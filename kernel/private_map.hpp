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

#include "../common/private_spaces.hpp"
#include "../common/types.hpp"

namespace hombre {

class HighPool;
class PhysAllocator;

// Gives every processor that runs tasks a top table of its own. Its slot
// for the guest shows the first 2 GiB as every processor does and, above
// them, the private window of the program the processor last ran. After
// this no top-level entry may be added: every upper-half slot gets its
// table now. False, with private memory off, when the tables cannot be
// had. Call once, from start, before other processors run tasks.
bool private_map_init(PhysAllocator& pages, HighPool& pool);

// Loads the calling processor's own top table, if it has one.
void private_map_enter_cpu();

// The machine's side of private memory for exec, after private_map_init.
PrivateHost private_map_host();

}
