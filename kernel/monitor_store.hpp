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

#include "../common/libs/chrome_theme.hpp"
#include "../common/monitor/monitor_prefs.hpp"
#include "../common/monitor/monitor_store.hpp"

// The monitor's theme, volume and hardware choices until they reach the boot
// store. The monitor picks from its interrupt, so the marks below use
// atomics only; the poll runs in normal context, beside net_poll_save.

namespace hombre {

// Marks the theme to be saved at the next poll.
void monitor_store_theme(chrome::Theme theme);

// Marks the master volume to be saved at the next poll, once it has rested
// kVolumeSaveDelayUs; `rested` skips the wait for a value read from an old
// prefs file.
void monitor_store_volume(const monitor_prefs::Volume& volume, bool rested = false);

// Saves the pending theme and hardware choice at once and the volume once it
// has rested, as one boot store write when any is due. Does nothing unless
// the boot store is on a volume.
void monitor_store_poll();

}
