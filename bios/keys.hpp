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

namespace hombre {

// The BIOS keyboard and timer, for the loader's prompts.

// The BIOS tick count at 0040:006C, 18.2 ticks a second. It goes back to 0
// at midnight.
u32 ticks();

// Waits about 10 ms with the BIOS timer running, so ticks() follows the
// clock.
void wait_10ms();

// True when a key waits in the BIOS buffer.
bool key_ready();

// Takes the next key from the BIOS buffer, waiting for one: the scan code
// in the high byte, the character in the low one.
u16 key_read();

// Empties the BIOS key buffer.
void drain_keys();

// True while either Shift key is held, as INT 16h AH=02h reports it.
bool boot_shift_held();

}
