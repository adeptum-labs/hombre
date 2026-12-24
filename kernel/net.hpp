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
#include "../common/monitor/monitor_request.hpp"
#include "../common/monitor/monitor_snapshot.hpp"
#include "../common/net/wifi_radio.hpp"
#include "mmio.hpp"
#include "page_alloc.hpp"

// The kernel's side of the network: the card, the stack over it and what the
// monitor asks of them. The boot CPU's timer tick drives the stack, so the
// network keeps going while the monitor holds the tasks and when a program
// hangs. Tasks on any processor reach it through the sockets, which take the
// stack's lock.

namespace hombre {

// Starts the stack and the sockets in pages of their own. A wired card and a
// WiFi radio are attached with the settings the boot volume holds, and the
// radio looks for the network saved there; without either the stack has
// only its loopback interface. Normal context on the boot CPU, once, after
// usb_volumes_find.
void net_start(const BootInfo& info, PhysAllocator& pages, MmioMapper& mmio);

// The machine's WiFi radio: fills out and returns true when there is one.
// Normal context, once, from net_start.
bool wifi_radio_start(PhysAllocator& pages, MmioMapper& mmio, net::wifi::Radio& out);

// For a warm restart, as net_quiesce: stops the radio's DMA. False when it
// did not stop.
bool wifi_radio_quiesce();

// The sockets' side of the stack's lock. enter turns interrupts off and waits
// for the lock; false, with nothing taken, once the stack has stopped.
bool net_stack_enter(void* ctx);
void net_stack_leave(void* ctx);

// When frames or socket events last moved, in clock_us time; 0 for never.
u64 net_last_activity_us();

// Saves settings the tick has put in force since the last call, and the log
// when the Network tab, or a trace kernel by itself, asked for it, then does
// the dev link's slow work. Normal context, where nothing else is using the
// disks, as it waits for the boot volume.
void net_poll_save();

// The boot CPU's tick: applies a waiting request, then polls the stack once,
// when the stack runs and its lock is free; otherwise nothing.
void net_tick();

// For the failsafe, whose CPU alone runs from now on: the lock the stopped
// work held is taken from it, so the dev link answers again. True when one did;
// the stack may then be in disorder, and the failsafe fences the ticks that
// follow.
bool net_failsafe_take();

// For a warm restart, with interrupts off and the other CPUs stopped: stops
// the card's DMA. False when the card did not stop.
bool net_quiesce();

// The monitor's host functions, both called from the boot CPU's interrupt.
void net_snapshot(MonitorNetwork& out);
void net_request(const MonitorRequest& request);

}
