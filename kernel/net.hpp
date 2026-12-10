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
#include "../common/monitor_request.hpp"
#include "../common/monitor_snapshot.hpp"
#include "mmio.hpp"
#include "page_alloc.hpp"

// The kernel's side of the network: the card, the stack over it and what the
// monitor asks of them. The boot CPU's timer tick drives everything, so the
// network keeps going while the monitor holds the tasks and when a program
// hangs.

namespace hombre {

// Finds the wired card, starts the stack in pages of its own and attaches the
// card with the settings the boot stick holds. Normal context on the boot CPU,
// once, after usb_volumes_find.
void net_start(const BootInfo& info, PhysAllocator& pages, MmioMapper& mmio);

// Saves settings the tick has put in force since the last call. Normal context,
// where nothing else is using the disks, as it waits for the boot stick.
void net_poll_save();

// The boot CPU's tick: applies a waiting request, then polls the stack once,
// when the stack runs and its lock is free; otherwise nothing.
void net_tick();

// For a warm restart, with interrupts off and the other CPUs stopped: stops
// the card's DMA. False when the card did not stop.
bool net_quiesce();

// The monitor's host functions, both called from the boot CPU's interrupt.
void net_snapshot(MonitorNetwork& out);
void net_request(const MonitorRequest& request);

}
