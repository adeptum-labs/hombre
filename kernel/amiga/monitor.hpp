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

#include "../monitor.hpp"

// What the system monitor shows and does of the running system.
namespace hombre::amiga {

// dos and intuition are up, so a requested theme can be applied.
extern constinit bool theme_system_ready;

// Has the system monitor follow the screen's pens.
void monitor_pen_watch(void*, const u32* pen_rgb);

// Applies a theme picked in the monitor, once nothing holds it up.
void poll_theme();

// What exec calls, with the lock held, for the monitor's next request:
// to suspend, resume or end a task, or to have one processor or all run them.
void take_rescue_request(void*);

// The functions the system monitor calls for it.
MonitorHost monitor_host();

}
