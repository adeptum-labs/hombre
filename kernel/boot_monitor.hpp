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

namespace hombre {

// The system monitor while the sad disk is on screen, before dos and the
// tasks exist: F12 opens its window over the boot's framebuffer and its disk
// requests reach boot_disk_request.
namespace boot_monitor {

// Gives the timer interrupt the boot's host. info must outlive the boot.
void start(const BootInfo& info);

// Drops the host, so the boot can go on and set the machine's own. A window
// that holds the screen keeps it, so that its close still reaches a host.
void stop();

// Whether the monitor holds the screen: the sad disk must leave it alone.
bool covered();

// Counts one poll of the boot's loop, which shows the boot runs.
void poll();

// Whether the user picked a theme or the volume in the monitor during this
// boot.
bool theme_picked();
bool volume_picked();

}

}
